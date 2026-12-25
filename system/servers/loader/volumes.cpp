// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "volumes.hpp"

#include <algorithm>
#include <cstring>
#include <kaos/abi/rights.h>
#include <kaos/abi/version.h>
#include <kaos/service/service.hpp>
#include <kaos/service/shared.hpp>

namespace kaos::loader {

using service::Ask;
using service::Hold;
using service::kcall;
using service::self;

namespace {

constexpr uint8_t kPriority = 100; // as the receivers
constexpr uint32_t kFid = 0;       // the one file that a thread has open
constexpr char kVfs[] = "application/x-vnd.kaos-vfs";
// status_t's values (Errors.h).
constexpr int32_t kGeneral = INT32_MIN, kIoError = kGeneral + 1, kBadValue = kGeneral + 5,
                  kNotAllowed = kGeneral + 15, kEntryNotFound = kGeneral + 0x6003,
                  kDeviceGone = kGeneral + 0xa00a;

uint64_t until()
{
	return service::now(*self().support) + kIoDeadline;
}

// The file behind kFid.
class ServedFile final : public Source
{
  public:
	ServedFile(fs::Session& server, const Caller& me) : server_(server), me_(me) {}
	int32_t read(uint64_t offset, std::span<std::byte> to) override
	{
		while (!to.empty()) {
			size_t done = 0;
			const int32_t s = server_.read(me_, kFid, offset, to, done);
			if (s != 0 || done == 0 || done > to.size()) {
				return s != 0 ? s : kIoError; // it has become shorter
			}
			offset += done;
			to = to.subspan(done);
		}
		return 0;
	}
	int32_t version(uint64_t& data_version, uint64_t& size) override
	{
		kaos_node_info i{};
		const int32_t s = server_.stat(me_, kFid, i);
		data_version = i.data_version;
		size = i.size;
		return s;
	}

  private:
	fs::Session& server_;
	const Caller& me_;
};

class OwnRooms final : public Rooms
{
  public:
	bool make(bool code, uint64_t pages, Room& out) override
	{
		out.memory = kcall(KAOS_SYS_MEM_CREATE, pages, code ? KAOS_MEM_EXEC : KAOS_MEM_EAGER).r1;
		out.pages = pages;
		out.at = out.memory == 0 ? nullptr
		                         : reinterpret_cast<std::byte*>(
		                               kcall(KAOS_SYS_VM_MAP, service::own_domain(), out.memory, 0,
									         pages, 0, uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE)
		                                   .r1);
		return out.at != nullptr;
	}
	void drop(Room& room) override
	{
		unmap(room);
		service::close(room.memory);
	}
	// What teams get: no way to change it, nor to end it. 0: there is no memory for the handle.
	static kaos_handle_t finish(Room& room, bool code)
	{
		unmap(room);
		if (!code && kcall(KAOS_SYS_MEM, KAOS_MEM_OP_SEAL, room.memory).status != KAOS_OK) {
			return 0;
		}
		return copy(room.memory, code);
	}
	static kaos_handle_t copy(kaos_handle_t memory, bool code)
	{
		return kcall(KAOS_SYS_CAP_COPY, memory,
		             uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_GRANT |
		                 (code ? uint32_t{KAOS_RIGHT_MAP_EXEC} : 0U))
		    .r1;
	}

  private:
	static void unmap(Room& room)
	{
		if (room.at != nullptr) {
			(void)kcall(KAOS_SYS_VM_UNMAP, service::own_domain(),
			            reinterpret_cast<uint64_t>(room.at), room.pages);
			room.at = nullptr;
		}
	}
};

void answer(const Caller& me, uint64_t token, uint32_t error, const ErrorDetail& detail)
{
	me.words[0] = detail.word[0];
	me.words[1] = detail.word[1];
	(void)kcall(KAOS_SYS_IPC_REPLY, token, error, kaos_meta(2, 0));
}

} // namespace

// The handles of images that were dropped; not under the lock.
void Volumes::bury_dead()
{
	std::vector<kaos_handle_t> dead;
	{
		const Hold hold(lock_);
		dead = cache_.take_dead();
	}
	for (kaos_handle_t& h : dead) {
		service::close(h);
	}
}

// ---- A receiver's part: it does not wait ----

void Volumes::load(Ask& ask)
{
	if (ask.count != 3 || ask.caps != 1 ||
	    (ask.words[0] & ~uint64_t{KAOS_LOAD_DIGEST | KAOS_LOAD_RESOURCES}) != 0) {
		return ask.answer(KAOS_LOADER_BAD_REQUEST);
	}
	// The vfs's own two volumes have no file that could be code: `/dev` has disks.
	const uint64_t volume = ask.words[1];
	if (volume > UINT32_MAX || (volume < KAOS_VOLUME_FIRST_DISK && volume != KAOS_VOLUME_BOOTFS)) {
		return ask.answer(KAOS_LOADER_NO_VOLUME);
	}
	const Hold hold(lock_);
	Worker* const w = worker_for(uint32_t(volume));
	if (w == nullptr || w->queue.size() >= kQueue ||
	    std::count_if(w->queue.begin(), w->queue.end(),
	                  [&](const Request& r) { return r.session == ask.badge; }) >= kOfSession) {
		return ask.answer(KAOS_LOADER_BUSY);
	}
	w->queue.push_back({.session = ask.badge,
	                    .token = 0,
	                    .file = ask.got[0],
	                    .flags = static_cast<uint32_t>(ask.words[0])});
	w->queue.back().token = ask.take_token();
	ask.got[0] = 0; // the thread's now
	(void)kcall(KAOS_SYS_SIGNAL_RAISE, w->wake, 1);
}

// The volume's thread; or one without a volume; or a new one; or one that has nothing to do.
Volumes::Worker* Volumes::worker_for(uint32_t volume)
{
#if defined(KAOS_LOADER_FLAW_ONE_THREAD)
	constexpr uint32_t kThreads = 1; // the control: a volume that hangs holds up all others
#else
	constexpr uint32_t kThreads = kVolumes;
#endif
	Worker *free = nullptr, *resting = nullptr;
	for (uint32_t i = 0; i < kThreads; i++) {
		Worker& w = workers_[i];
		if (w.volume == volume && w.wake != 0) {
			return &w;
		}
		const bool started = w.wake != 0, rests = started && w.queue.empty() && !w.busy;
		free = free == nullptr && (!started || (rests && w.volume == 0)) ? &w : free;
		resting = resting == nullptr && rests ? &w : resting;
	}
	Worker* const w = free != nullptr ? free : resting;
	if (w == nullptr) {
		return nullptr;
	}
	if (w->wake == 0) {
		w->all = this;
		w->wake = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
		if (w->wake == 0 ||
		    !service::spawn(work, reinterpret_cast<uint64_t>(w), kPriority, "loader.volume")) {
			service::close(w->wake);
			return nullptr;
		}
	}
	// A volume without a thread has nobody who sees it go.
	cache_.forget_volume(w->volume);
	w->volume = volume;
	return w;
}

// ---- The threads ----

void Volumes::work(uint64_t worker)
{
	Worker& w = *reinterpret_cast<Worker*>(worker);
	Volumes& all = *w.all;
	w.server.patience = kIoDeadline;
	for (;;) {
		Request r;
		uint32_t volume = 0;
		{
			const Hold hold(all.lock_);
			w.busy = !w.queue.empty();
			if (w.busy) {
				r = w.queue.front();
				w.queue.pop_front();
				volume = w.volume;
			}
		}
		if (volume != 0) {
			all.serve(w, volume, r);
			service::close(r.file);
			all.bury_dead();
		} else {
			(void)kcall(KAOS_SYS_SIGNAL_WAIT, w.wake, 1);
		}
	}
}

void Volumes::serve(Worker& w, uint32_t volume, const Request& r)
{
	const Caller me = service::me();
	kaos_node_info node{};
	ErrorDetail detail;
	uint32_t error = redeem(w, volume, r, me, node, detail);
	Image image;
	Entry* entry = nullptr;
	Hash digest{};
	Resources rsrc; // this answer's own handle
	if (error == 0) {
		error = (node.mode & KAOS_MODE_TYPE) != KAOS_MODE_FILE ? uint32_t{KAOS_LOADER_NO_FILE}
		        : volume == KAOS_VOLUME_BOOTFS
		            ? from_boot(r, node, image, detail)
		            : from_file(w, volume, r, me, node, entry, digest, rsrc, detail);
		(void)w.server.close(me, kFid);
	}
	if (error == KAOS_LOADER_NO_VOLUME) {
		// A number that a client made up, or a volume that has gone: the thread is free again.
		const Hold hold(lock_);
		cache_.forget_volume(volume);
		w.volume = w.queue.empty() ? 0 : w.volume;
	}
	if (error != 0) {
		service::close(rsrc.memory);
		return answer(me, r.token, error, detail);
	}
	if (entry != nullptr) { // pinned, so its handles are good until the answer has left
		image = entry->image;
		if ((r.flags & KAOS_LOAD_DIGEST) != 0) {
			std::copy(digest.begin(), digest.end(), image.digest);
		}
		image.rsrc = rsrc.memory;
		image.rsrc_size = rsrc.size;
	}
	const uint64_t meta = write_reply(me.words, image);
	(void)kcall(KAOS_SYS_IPC_REPLY, r.token, 0, meta);
	if (entry != nullptr) {
		const Hold hold(lock_);
		cache_.unpin(*entry);
		service::close(rsrc.memory);
	} else {
		BootImages::close(image);
	}
}

// A session with the volume's server, from the vfs, which is who `init` says it is.
uint32_t Volumes::connect(Worker& w, uint32_t volume, const Caller& me, ErrorDetail& detail)
{
	if (w.connected == volume) {
		return 0;
	}
	w.server.close_all();
	w.connected = 0;
	for (uint32_t tries = 0; tries < 2; tries++) {
		if (w.vfs == 0) {
			if (service::lookup(me, kVfs, until(), w.vfs) != KAOS_INIT_DONE) {
				detail.word[0] = volume;
				return KAOS_LOADER_NO_VOLUME;
			}
		}
		me.words[0] = volume;
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, w.vfs, KAOS_VFS_CONNECT,
		                                         kaos_meta(1, 0), until(), 0);
		if (r.status == KAOS_REVOKED || r.status == KAOS_CANCELED) {
			service::close(w.vfs); // it was started again
			continue;
		}
		if (r.status != KAOS_OK) {
			detail.word[0] = r.status;
			return KAOS_LOADER_IO;
		}
		if (r.r1 == KAOS_FS_DONE && kaos_meta_recv_caps(r.r2) == 1) {
			w.server.adopt(me.words[kaos_meta_words(r.r2) - 1]);
			w.connected = volume;
			return 0;
		}
		detail.word[0] = volume;
		return r.r1 == KAOS_FS_NOT_READY ? KAOS_LOADER_BUSY : KAOS_LOADER_NO_VOLUME;
	}
	detail.word[0] = volume;
	return KAOS_LOADER_NO_VOLUME;
}

// The client's file as kFid, if it is an export of this volume's server with both rights.
uint32_t Volumes::redeem(Worker& w, uint32_t volume, const Request& r, const Caller& me,
                         kaos_node_info& node, ErrorDetail& detail)
{
#if defined(KAOS_LOADER_FLAW_CALLS_CLIENT)
	// The control: it asks the client's own endpoint what the badge is.
	(void)kaos_syscall_short(KAOS_SYS_IPC_CALL, r.file, KAOS_FS_PROBE, kaos_meta(0, 0), until(), 0);
#endif
	for (uint32_t tries = 0; tries < 2; tries++) {
		if (const uint32_t error = connect(w, volume, me, detail); error != 0) {
			return error;
		}
		const int32_t s = w.server.redeem(me, r.file, kFid,
		                                  uint32_t{KAOS_FS_READ} | KAOS_FS_EXECUTE, false, &node);
		switch (s) {
		case 0:
			return 0;
		case kDeviceGone: { // the volume has gone, or the vfs with all its volumes
			w.connected = 0;
			const Hold hold(lock_);
			cache_.forget_volume(volume);
			continue;
		}
		case kNotAllowed:
			detail.word[0] = uint32_t{KAOS_FS_READ} | KAOS_FS_EXECUTE;
			return KAOS_LOADER_NO_RIGHTS;
		case kBadValue:
		case kEntryNotFound:
			return KAOS_LOADER_NO_FILE;
		default:
			// What the server has made of the number is not known: another session, then.
			w.connected = 0;
			detail.word[0] = static_cast<uint64_t>(int64_t{s});
			return KAOS_LOADER_IO;
		}
	}
	detail.word[0] = volume;
	return KAOS_LOADER_NO_VOLUME;
}

// Nothing is copied: a slice of the boot image, as with LOAD_BOOT.
uint32_t Volumes::from_boot(const Request& r, const kaos_node_info& node, Image& out,
                            ErrorDetail& detail)
{
	if (node.ino == 0 || node.ino > boot_.files().count()) {
		return KAOS_LOADER_NO_FILE;
	}
	return boot_.load(boot_.files().name(uint32_t(node.ino - 1)), r.flags, out, detail);
}

uint32_t Volumes::from_file(Worker& w, uint32_t volume, const Request& r, const Caller& me,
                            const kaos_node_info& node, Entry*& out, Hash& digest, Resources& rsrc,
                            ErrorDetail& detail)
{
	const FileKey file{.volume = volume, .node = node.ino};
	const bool wants = (r.flags & KAOS_LOAD_DIGEST) != 0;
	const bool resources = (r.flags & KAOS_LOAD_RESOURCES) != 0;
	const bool stable = (node.flags & KAOS_NODE_UNSTABLE) == 0;
	const auto taken = [&](Entry& e) -> uint32_t { // under the lock
		if (!cache_.use(r.session, e)) {
			return KAOS_LOADER_LIMIT;
		}
		Cache::pin(e);
		out = &e;
		return 0;
	};
	if (stable) {
		const Hold hold(lock_);
		Resources kept;
		if (Entry* const e = cache_.by_file(file, node.data_version, wants ? &digest : nullptr,
		                                    resources ? &kept : nullptr);
		    e != nullptr) {
			// The file may be forgotten before the answer has left.
			rsrc = {.memory = kept.memory != 0 ? OwnRooms::copy(kept.memory, false) : 0,
			        .size = kept.size};
			return rsrc.memory == 0 && kept.memory != 0 ? uint32_t{KAOS_LOADER_NO_MEMORY}
			                                            : taken(*e);
		}
	}
	ServedFile source(w.server, me);
	OwnRooms rooms;
	FileImage made;
	const elf::Limits limits{.abi_version = KAOS_ABI_VERSION,
	                         .isa_have = self().support->isa_common};
	uint32_t error = read_image(source, rooms, limits, r.flags, made, detail);
	if (error == KAOS_LOADER_NO_MEMORY) {
		{
			const Hold hold(lock_);
			cache_.trim(0);
		}
		bury_dead();
		error = read_image(source, rooms, limits, r.flags, made, detail);
	}
	if (error != 0) {
		return error;
	}
	digest = made.digest;
	Resources kept;
	if (made.rsrc.memory != 0) {
		kept = {.memory = OwnRooms::finish(made.rsrc, false), .size = made.rsrc_size};
		rsrc = {.memory = kept.memory != 0 ? OwnRooms::copy(kept.memory, false) : 0,
		        .size = made.rsrc_size};
		rooms.drop(made.rsrc);
		if (rsrc.memory == 0) {
			service::close(kept.memory);
			rooms.drop(made.text);
			rooms.drop(made.data);
			return KAOS_LOADER_NO_MEMORY;
		}
	}
	const uint64_t bytes = (made.text.pages + made.data.pages) * 4096;
	const auto known = [&](Entry& e) -> uint32_t { // under the lock
		if (stable) {
			cache_.identify(file, made.version, e, wants ? &digest : nullptr,
			                resources ? &kept : nullptr);
			kept.memory = 0;
		}
		return taken(e);
	};
	const auto find = [&](bool& found) -> uint32_t {
		const Hold hold(lock_);
		Entry* const e = cache_.by_content(made.content);
		found = e != nullptr;
		return found ? known(*e) : 0;
	};
	bool found = false;
	error = find(found);
	if (!found) {
		made.image.text = OwnRooms::finish(made.text, true);
		made.image.image = OwnRooms::finish(made.data, false);
		if (made.image.text == 0 || made.image.image == 0) {
			BootImages::close(made.image);
			error = KAOS_LOADER_NO_MEMORY;
		} else {
			// Another volume's thread may have been faster with the same contents.
			const Hold hold(lock_);
			Entry* e = cache_.by_content(made.content);
			if (e == nullptr) {
				e = &cache_.add(made.image, bytes, made.content);
				made.image.text = made.image.image = 0;
			}
			error = known(*e);
		}
		BootImages::close(made.image);
	}
	rooms.drop(made.text);
	rooms.drop(made.data);
	service::close(kept.memory); // nobody could say which version of the file it is
	return error;
}

} // namespace kaos::loader
