// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.2 §5.2 over LLD-06.4's engine and LLD-06.8's cache.
#include "volume.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <kaos/kfs/node.hpp>

namespace kaos::kfs {
namespace {

using FsStep = fsserver::Step;

constexpr u64 kPage = fsserver::kPageBytes;
// A call that has missed so often waits where it is: others may take away again and again what
// was read for it.
constexpr u32 kMissesMax = 1000;
constexpr u64 kRoomCommits = 8;      // so many a call waits for room, at the most
constexpr i64 kBuryMost = 1'000'000; // ns of one turn for deleted nodes
constexpr u64 kShareLeast = 1024;    // pages; with less a server only waits for its disk
constexpr u64 kMapRoom = 256; // pages that must have room before a file is mapped for writing

int32_t status_of(Error e)
{
	switch (e) {
	case Error::None:
		return fsserver::kOk;
	case Error::NoEntry:
		return fsserver::kEntryNotFound;
	case Error::Exists:
		return fsserver::kFileExists;
	case Error::NotDir:
		return fsserver::kNotADirectory;
	case Error::IsDir:
		return fsserver::kIsADirectory;
	case Error::NotEmpty:
		return fsserver::kDirectoryNotEmpty;
	case Error::Full:
		return fsserver::kDeviceFull;
	case Error::ReadOnly:
		return fsserver::kReadOnlyDevice;
	case Error::BadValue:
		return fsserver::kBadValue;
	case Error::NameTooLong:
		return fsserver::kNameTooLong;
	case Error::Unsupported:
		return fsserver::kNotSupported;
	case Error::Busy:
		return fsserver::kBusy;
	case Error::Io:
	case Error::NotMounted:
		break;
	}
	return fsserver::kIoError;
}

Bytes bytes_of(std::string_view s)
{
	return {reinterpret_cast<const u8*>(s.data()), s.size()};
}

} // namespace

Served::Served(const Host& host, const fsserver::CacheOptions& cache)
    : host_(host), cache_(*host.kernel, cache), pages_(cache_),
      engine_(*host.device, pages_, *host.clock, *this)
{
	pages_.use(engine_);
	last_commit_ = host_.clock->now();
}

void Served::note(const std::string& text)
{
	if (host_.note) {
		host_.note(text);
	} else {
		log(text);
	}
}

void Served::log(const std::string& text)
{
	if (host_.log) {
		host_.log(text);
	}
}

// The engine's step until it no longer misses; of a call that may be asked again, once. But one
// that has changed something already goes on to its end, or it would do that twice.
template <class F> FsStep Served::drive(F&& step)
{
	const Engine::Later quiet(engine_, behind_);
	for (bool shed = false, waited = false;;) {
		const kfs::Step s = step(); // K
		if (s.error == Error::Full && !shed && cache_.exposed() != 0) {
			shed = true; // pages of mappings keep room that others need more
			cache_.shed();
			continue;
		}
		if (s.error == Error::Full && !waited) {
			const Room room = await_room();
			if (room == Room::Later) {
				return FsStep::missed();
			}
			waited = true;
			if (room == Room::Again) {
				continue;
			}
		}
		if (!s.miss()) {
			return s.done() ? FsStep{} : FsStep::fail(status_of(s.error));
		}
		if (dead_ || !engine_.waiting()) {
			dead_ = true; // it would never end
			return FsStep::fail(fsserver::kIoError);
		}
		if (call_ != 0 && engine_.ops() == ops_before_ && waits_[call_].misses++ < kMissesMax) {
			return FsStep::missed();
		}
		if (!host_.wait()) {
			dead_ = true;
			return FsStep::fail(fsserver::kIoError);
		}
		news_ = engine_.pump() || news_;
	}
}

// What was deleted comes back after two commits, and a deleted node's room after it was buried. A
// call that needs it waits for that, and hears "full" only if it does not come.
Served::Room Served::await_room()
{
#if defined(KAOS_KFS_FLAW_NO_ROOM_WAIT)
	if (kRoomCommits != 0) {
		return Room::None; // the control
	}
#endif
	if (dead_ || making_room_ || !engine_.room_coming()) {
		return Room::None;
	}
	if (call_ == 0) {
		making_room_ = true;
		bool more = true;
		while (more && drive([&] { return engine_.background_step(more); }).done()) {
		}
		for (unsigned i = 0; i < 2 && !dead_; i++) {
			engine_.hasten();
			(void)commit();
		}
		making_room_ = false;
		return Room::Again;
	}
	if (engine_.ops() != ops_before_) {
		return Room::None; // half of it is done: it cannot be asked again
	}
	u64& last = waits_[call_].room;
	last = last != 0 ? last : finished_ + kRoomCommits;
	if (finished_ >= last) {
		return Room::None;
	}
	starved_ = wanted_ = true;
	engine_.hasten();
	engine_.hurry();
	return Room::Later;
}

// Deleted nodes go in the background. The more of them wait, the more go in one turn: else a
// program that makes and removes files faster than the turns come fills the volume with them.
bool Served::bury()
{
	bool more = false;
#if defined(KAOS_KFS_FLAW_BURY_ONE)
	const std::size_t most = 1; // the control
#else
	const std::size_t most = starved_ ? ~std::size_t{0} : 1 + engine_.unburied() / 8;
#endif
	const i64 start = host_.clock->now();
	for (std::size_t i = 0; i < most; i++) {
		const kfs::Step s = engine_.background_step(more);
		if (s.miss() || !more) {
			return false;
		}
		const i64 now = host_.clock->now();
		if (now < start || now - start > kBuryMost) {
			break;
		}
	}
	return more;
}

bool Served::begin(uint64_t call)
{
#if defined(KAOS_KFS_FLAW_WAIT_HERE)
	call = 0; // the control: whoever misses waits here, and everybody else behind it
#endif
	call_ = call;
	ops_before_ = engine_.ops();
	return true;
}

void Served::end(uint64_t call, bool answered)
{
	call_ = 0;
	if (answered) {
		waits_.erase(call);
	}
}

bool Served::arrived()
{
	const bool any = engine_.pump() || news_;
	news_ = false;
	return any;
}

bool Served::probe(Superblock& out)
{
	// The four slots, as a mount reads them; the newest that is whole says what the volume is.
	const BlockInfo disk = host_.device->info();
	const u64 bytes = disk.units * disk.unit;
	bool found = false;
	for (unsigned slot = 0; slot < 4 && bytes >= 4 * kMiB; slot++) {
		alignas(8) u8 block[kSuperSize];
		const BlockRequest r{.id = 0x70000000 + slot,
		                     .op = BlockRequest::Read,
		                     .fua = false,
		                     .first = slot_place(bytes, slot) / disk.unit,
		                     .units = u32(kSuperSize / disk.unit),
		                     .data = block};
		if (!host_.device->submit(r)) {
			return false;
		}
		BlockCompletion c{};
		while (!host_.device->next(c)) {
			if (!host_.wait()) {
				return false;
			}
		}
		Superblock sb{};
		if (c.ok &&
		    check_superblock(std::span<const u8, kSuperSize>(block), bytes, slot, sb) ==
		        Damage::None &&
		    (!found || sb.txn > out.txn)) {
			out = sb;
			found = true;
		}
	}
	return found;
}

bool Served::mount(bool read_only)
{
	const FsStep s = drive([&] { return engine_.mount({.read_only = read_only}); });
	last_commit_ = host_.clock->now();
	return s.done();
}

bool Served::unmount()
{
	if (!engine_.mounted()) {
		return true;
	}
	if (!commit()) {
		return false;
	}
	return drive([&] { return engine_.unmount(); }).done();
}

// The time of what a mapping has stored: who watches the volume is asked before and told after.
FsStep Served::store(u64 ino)
{
	const auto change = [&] {
		const kfs::Step s = engine_.stored(ino);
		return s.miss() ? FsStep::missed() : s.done() ? FsStep{} : FsStep::fail(status_of(s.error));
	};
	if (observer == nullptr) {
		return change();
	}
	const u64 call = call_, ops = ops_before_;
	(void)begin(kStoreCall);
	const FsStep s = observer->storing(ino, change);
	end(kStoreCall, !s.miss());
	call_ = call;
	ops_before_ = ops;
	return s;
}

// What mappings have stored gets a time and a new data_version; mappings that are gone give
// their room back; then the engine's commit. As far as it comes without waiting.
void Served::commit_turn()
{
	if (commit_ == Commit::None) {
		if (!wanted_ || dead_) {
			return;
		}
		wanted_ = false;
		begun_++;
		last_commit_ = host_.clock->now();
		std::vector<u64> ended;
		stored_.clear();
		cache_.collect(stored_, ended);
		for (const u64 ino : ended) {
			if (std::find(stored_.begin(), stored_.end(), ino) == stored_.end()) {
				stored_.push_back(ino);
			}
		}
		commit_ = Commit::Stored;
	}
	if (commit_ == Commit::Stored) {
		while (!stored_.empty() && !engine_.read_only()) {
			if (store(stored_.back()).miss()) {
				dead_ = dead_ || !engine_.waiting();
				return;
			}
			stored_.pop_back();
		}
		stored_.clear();
		engine_.request_commit();
		commit_ = Commit::Engine;
	}
	kfs::Step s;
	if (!engine_.read_only()) {
		s = engine_.commit_step();
		if (s.miss()) {
			dead_ = dead_ || !engine_.waiting();
			return;
		}
	}
	commit_ = Commit::None;
	finished_ = begun_;
	news_ = true;
	starved_ = false; // who still lacks room says so again
	if (!s.done()) {
		failed_ = begun_;
		log("kfs: a commit failed, status " + std::to_string(status_of(s.error)));
	}
}

// A commit that begins now, to its end.
bool Served::commit()
{
	const u64 mine = begun_ + 1;
	while (finished_ < mine && !dead_) {
		engine_.hurry();
		wanted_ = wanted_ || begun_ < mine;
		commit_turn();
		if (finished_ >= mine || commit_ == Commit::None || dead_) {
			continue;
		}
		if (!host_.wait()) {
			dead_ = true;
			break;
		}
		news_ = engine_.pump() || news_;
	}
	return !dead_ && failed_ < mine;
}

bool Served::commit_due() const
{
	return cache_.dirty() > kDirtyMax || host_.clock->now() >= last_commit_ + commit_every();
}

// LLD-06.4 §4.11: every 30 days, and when asked. One step, and then a pause of seven times as
// long as it took: at most 1/8 of the disk's time.
void Served::scrub_piece(bool wait)
{
	const i64 start = host_.clock->now();
	if (!automatic_ && !asked_) {
		return; // a pass that is under way stays where it is
	}
	if (!engine_.scrub_stat().running) {
		asked_ = false;
		if (!automatic_) {
			return;
		}
		if (engine_.read_only() || start - engine_.scrub_last() < kScrubEvery) {
			return;
		}
		note("kfs: scrub: begins");
		engine_.scrub_start();
	}
	// The clock may have been set: a pause is never longer than its longest.
	if (start < next_scrub_ && next_scrub_ - start <= kScrubStepMax * kScrubShare) {
		return;
	}
	bool more = false;
	kfs::Step s = engine_.scrub_step(more);
	scrub_began_ = scrub_began_ != 0 ? scrub_began_ : start;
	if (s.miss() && !wait) {
		dead_ = dead_ || !engine_.waiting();
		return; // a turn after the disk has answered goes on with it
	}
	if (s.miss()) {
		(void)drive([&] { return s = engine_.scrub_step(more); });
	}
	if (s.error == Error::Full) {
		wanted_ = true; // what is freed has to be on the disk before it can be used
	}
	const i64 now = host_.clock->now(),
	          took = std::clamp<i64>(now - scrub_began_, 0, kScrubStepMax);
	scrub_began_ = 0;
	next_scrub_ = now + std::max(took * (kScrubShare - 1), kScrubPause);
}

FsStep Served::scrub(bool start)
{
	asked_ = start;
	if (start) {
		engine_.scrub_start();
		next_scrub_ = 0;
	} else {
		engine_.scrub_stop();
	}
	return {};
}

FsStep Served::automatic(bool on)
{
	automatic_ = on;
	return {};
}

FsStep Served::scrub_state(uint64_t from, std::span<kaos_fs_bad> bad, size_t& count,
                           kaos_fs_tend& out)
{
	const Engine::ScrubStat stat = engine_.scrub_stat();
	out = {.running = stat.running ? 1U : 0U,
	       .last = u64(engine_.scrub_last() / 1'000'000'000),
	       .nodes = stat.nodes,
	       .healed = stat.healed,
	       .lost = stat.lost,
	       .blocks = stat.blocks,
	       .bad = stat.bad};
	const std::vector<Engine::ScrubBad>& all = engine_.scrub_bad();
	count = from < all.size() ? std::min<size_t>(bad.size(), all.size() - from) : 0;
	for (size_t i = 0; i < count; i++) {
		bad[i] = {.ino = all[from + i].ino, .offset = all[from + i].offset};
	}
	return {};
}

bool Served::tend(bool now, bool idle)
{
	if (!engine_.mounted() || dead_) {
		return false;
	}
	if (now || commit_due()) {
		(void)commit();
	}
	bool more = false;
	if (!engine_.read_only()) {
		(void)drive([&] { return engine_.background_step(more); });
		more = more && bury();
	}
	if (idle && !more) {
		scrub_piece(true);
	}
	cache_.balance();
	engine_.trim(4096);
	if (readers_.size() > 1024) {
		readers_.clear();
	}
	return more;
}

bool Served::turn(bool idle)
{
	if (!engine_.mounted() || dead_) {
		return false;
	}
	wanted_ = wanted_ || commit_due();
	commit_turn();
	bool more = commit_ == Commit::Engine ? engine_.copying() : wanted_ && !dead_;
	if (!engine_.read_only()) {
		more = bury() || more;
	}
	if (scrub_began_ != 0 || (idle && !more && commit_ == Commit::None)) {
		scrub_piece(false);
	}
	cache_.balance();
	engine_.trim(4096);
	if (readers_.size() > 1024) {
		readers_.clear();
	}
	return more || news_;
}

void Served::pressure(bool critical)
{
	// §4.6: dirty and held pages cannot go, so a commit; then an eighth, or all that is clean.
	(void)commit();
	(void)cache_.trim(critical ? cache_.pages() : cache_.pages() / 8 + 1, critical);
	if (critical) {
		engine_.trim(0);
	}
}

void Served::memory_share(uint64_t pages)
{
	cache_.set_budget(std::max<u64>(pages, kShareLeast));
}

FsStep Served::room_to_expose(u64 pages)
{
#if defined(KAOS_KFS_FLAW_NO_ROOM_ASKED)
	(void)pages;
	return {}; // the control: a mapping takes what it likes, and the commit finds no place
#else
	return drive([&] {
		return engine_.room_for_mapped(pages) ? kfs::Step{} : kfs::Step::fail(Error::Full);
	});
#endif
}

Served::Fault Served::fault(u64 value, u64 page)
{
	u64 ino = 0, first = 0;
	if (!cache_.find(value, ino, first)) {
		return Fault::Refused;
	}
	page += first;
	Inode n{};
	if (const FsStep s = drive([&] { return engine_.stat(ino, n); }); !s.done()) {
		return s.miss() ? Fault::Later : Fault::Refused;
	}
	if (page >= (n.size + kPage - 1) / kPage) {
		return Fault::Refused;
	}
	if (cache_.has(ino, page)) {
		return Fault::Done; // two threads faulted
	}
	cache_.balance(); // before the page comes, not after: it is clean, and would go again
	bool around = true;
	if (cache_.unstable(ino) && !engine_.read_only()) {
		// §4.7: it may be stored into as soon as it is there, so it needs its room now.
#if !defined(KAOS_KFS_FLAW_NO_ROOM_ASKED)
		around = engine_.room_for_mapped(16);
#endif
		if (!around) {
			if (const FsStep s = room_to_expose(1); !s.done()) {
				return s.miss() ? Fault::Later : Fault::Refused;
			}
		}
	}
	// The 16 around it; if one of them cannot be read, only a fault on that one fails.
	FsStep s = drive([&] {
		return around ? engine_.page_in(ino, page & ~u64{15}, 16) : engine_.page_in(ino, page, 1);
	});
	if (!s.done() && !s.miss()) {
		s = drive([&] { return engine_.page_in(ino, page, 1); });
	}
	return s.miss()                            ? Fault::Later
	       : s.done() && cache_.has(ino, page) ? Fault::Done
	                                           : Fault::Refused;
}

uint32_t Served::capabilities() const
{
	return uint32_t{KAOS_FS_IS_PERSISTENT} | KAOS_FS_HAS_ATTR | KAOS_FS_HAS_MIME |
	       KAOS_FS_HAS_QUERY | (engine_.read_only() ? uint32_t{KAOS_FS_IS_READONLY} : 0);
}

FsStep Served::info(kaos_fs_info& out)
{
	if (!engine_.mounted()) {
		return FsStep::fail(fsserver::kIoError);
	}
	const VolumeInfo i = engine_.info();
	const Superblock& sb = engine_.superblock();
	out = {};
	out.root = kRootIno;
	out.block_size = kPage;
	out.blocks = i.blocks;
	out.free_blocks = i.free_blocks;
	out.nodes = i.nodes;
	std::memcpy(out.uuid, sb.uuid, sizeof out.uuid);
	std::snprintf(out.fs_name, sizeof out.fs_name, "kfs");
	std::snprintf(out.volume_name, sizeof out.volume_name, "%s", i.name.c_str());
	return {};
}

FsStep Served::stat(fsserver::Ino node, kaos_node_info& out)
{
	Inode n{};
	const FsStep s = drive([&] { return engine_.stat(node, n); });
	if (!s.done()) {
		return s;
	}
	out = {};
	out.ino = node;
	out.size = n.size;
	out.allocated = n.allocated * kPage;
	out.data_version = n.data_version;
	out.created = n.created;
	out.modified = n.modified;
	out.changed = n.changed;
	out.accessed = n.accessed;
	out.mode = n.mode;
	out.uid = n.uid;
	out.gid = n.gid;
	out.links = n.links;
	out.flags = ((n.flags & kInodeAttrs) != 0 ? uint32_t{KAOS_NODE_HAS_ATTRIBUTES} : 0) |
	            (cache_.unstable(node) ? uint32_t{KAOS_NODE_UNSTABLE} : 0);
	out.io_size = uint32_t(kPage);
	out.txn = n.txn;
	return {};
}

FsStep Served::lookup(fsserver::Ino directory, std::string_view name, fsserver::Ino& out)
{
	DirEntry e;
	const FsStep s = drive([&] { return engine_.lookup(directory, name, e); });
	out = e.ino;
	return s;
}

FsStep Served::parent(fsserver::Ino directory, fsserver::Ino& out)
{
	if (directory == kRootIno) {
		out = kRootIno;
		return {};
	}
	std::string name;
	return drive([&] { return engine_.name_of(directory, out, name); });
}

FsStep Served::name_of(fsserver::Ino node, fsserver::Ino& directory, std::string& name)
{
	return drive([&] { return engine_.name_of(node, directory, name); });
}

// ---- Indexes, and what a query walks (LLD-06.5) ----

FsStep Served::index_create(std::string_view name, uint32_t type)
{
	// kIndexes for each volume (LLD-06.5 §2).
	Engine::IndexStat stat;
	uint32_t have = 0;
	for (uint64_t after = 0; engine_.index_stat(after, stat); after = stat.id) {
		have++;
	}
	if (have >= 128) {
		return FsStep::fail(fsserver::kNoMemory);
	}
	return drive([&] { return engine_.create_index(name, type); });
}

FsStep Served::index_remove(std::string_view name)
{
	return drive([&] { return engine_.remove_index(name); });
}

FsStep Served::index_list(uint64_t cookie, fsserver::IndexEntry& out)
{
	Engine::IndexStat stat;
	out = {};
	if (!engine_.index_stat(cookie, stat)) {
		return {};
	}
	out.name = stat.name;
	out.type = stat.type;
	out.state = stat.state;
	out.entries = stat.entries;
	// How far the building has come, by the nodes' numbers.
	const uint64_t all = std::max<uint64_t>(engine_.next_ino(), 1);
	out.built =
	    stat.state != kRootBuilding ? 1000 : uint32_t(std::min(stat.cursor, all) * 1000 / all);
	out.next = stat.id;
	return {};
}

bool Served::index_info(std::string_view name, uint32_t& type, bool& ready)
{
	Engine::IndexStat stat;
	for (uint64_t after = 0; engine_.index_stat(after, stat); after = stat.id) {
		if (stat.name == name && stat.state != kRootRemoving) {
			type = stat.type;
			ready = stat.state == kRootReady;
			return true;
		}
	}
	return false;
}

FsStep Served::index_next(std::string_view name, std::span<const uint8_t> after, std::string& key,
                          const Wanted& wanted)
{
	bool end = false;
	const FsStep s = drive([&] { return engine_.index_next(name, after, key, end, wanted); });
	if (s.done() && end) {
		key.clear();
	}
	return s;
}

FsStep Served::node_next(fsserver::Ino after, fsserver::Ino& out)
{
	bool end = false;
	u64 ino = 0;
	const FsStep s = drive([&] { return engine_.next_node(after, ino, end); });
	out = s.done() && !end ? ino : 0;
	return s;
}

FsStep Served::names_of(fsserver::Ino node, uint64_t cookie[2], fsserver::Ino& directory,
                        std::string& name, bool& more)
{
	bool end = false;
	u64 dir = cookie[0], sequence = cookie[1];
	const FsStep s = drive([&] { return engine_.names_of(node, dir, sequence, name, end); });
	if (!s.done()) {
		return s;
	}
	directory = end ? 0 : dir;
	more = !end;
	cookie[0] = dir;
	cookie[1] = sequence;
	return {};
}

FsStep Served::read_dir(fsserver::Ino directory, uint64_t cookie, fsserver::DirEntry& out)
{
	// The cookie is the sequence number of the entry before: it stays right whatever is
	// entered or removed meanwhile (LLD-06.3 §3.6).
	DirEntry e;
	bool end = false;
	const FsStep s = drive([&] { return engine_.read_dir(directory, cookie, e, end); });
	out = {};
	if (s.done() && !end) {
		out.ino = e.ino;
		out.type = e.type;
		out.name = e.name;
		out.next = e.sequence;
	}
	return s;
}

FsStep Served::read_link(fsserver::Ino node, std::string& text)
{
	Inode n{};
	if (const FsStep s = drive([&] { return engine_.stat(node, n); }); !s.done()) {
		return s;
	}
	if ((n.mode & kModeType) != kModeLink) {
		return FsStep::fail(fsserver::kBadValue);
	}
	text.assign(n.size, '\0');
	std::size_t got = 0;
	const FsStep s = drive([&] {
		return engine_.read(node, 0, {reinterpret_cast<u8*>(text.data()), text.size()}, got);
	});
	text.resize(got);
	return s;
}

FsStep Served::read(fsserver::Ino node, uint64_t offset, std::span<uint8_t> to, uint32_t& count)
{
	cache_.balance();
	std::size_t got = 0;
	const FsStep s = drive([&] { return engine_.read(node, offset, to, got); });
	count = uint32_t(got);
	if (s.done() && got != 0) {
		// §4.3: ahead of a reader that goes on where it stopped. The requests go out and
		// nobody waits for them.
		u64 first = 0, pages = 0;
		readers_[node].read(offset, got, first, pages);
		if (pages != 0 && (!cache_.unstable(node) || engine_.room_for_mapped(pages))) {
			const Engine::Later quiet(engine_);
			(void)engine_.page_in(node, first, pages);
			(void)engine_.waiting(); // it sends them
		}
	}
	return s;
}

FsStep Served::create(fsserver::Ino directory, std::string_view name, uint32_t mode,
                      std::string_view text, fsserver::Ino& out)
{
	return drive([&] { return engine_.create(directory, name, mode, text, out); });
}

FsStep Served::link(fsserver::Ino directory, std::string_view name, fsserver::Ino node)
{
	return drive([&] { return engine_.link(directory, name, node); });
}

FsStep Served::remove(fsserver::Ino directory, std::string_view name)
{
	const FsStep s = drive([&] { return engine_.remove(directory, name); });
	more_ = more_ || s.done();
	return s;
}

FsStep Served::rename(fsserver::Ino from, std::string_view name, fsserver::Ino to,
                      std::string_view new_name)
{
	return drive([&] { return engine_.rename(from, name, to, new_name); });
}

FsStep Served::write(fsserver::Ino node, uint64_t offset, std::span<const uint8_t> from,
                     uint32_t& count)
{
	cache_.balance();
	// §4.6: a cache that is full of what cannot go makes writers wait for the commit, and so does
	// a commit that has copied what it came for (LLD-06.4 §4.4). It never fails a write.
	const bool full = cache_.dirty() > cache_.budget() - cache_.budget() / 4;
	if (!engine_.read_only() && (full || (call_ != 0 && engine_.crowded()))) {
		if (call_ != 0) {
			wanted_ = wanted_ || commit_ == Commit::None;
			news_ = news_ || commit_ == Commit::None; // so that the loop does not sleep on it
			return FsStep::missed();
		}
		(void)commit();
	}
	const FsStep s = drive([&] { return engine_.write(node, offset, from); });
	count = s.done() ? uint32_t(from.size()) : 0;
	return s;
}

FsStep Served::set_stat(fsserver::Ino node, const fsserver::Change& c)
{
	if ((c.mask & KAOS_FS_SET_SIZE) != 0) {
		if (const FsStep s = drive([&] { return engine_.set_size(node, c.size); }); !s.done()) {
			return s;
		}
	}
	StatChange change{};
	const auto take = [&](uint32_t bit, u32 what) {
		change.what |= (c.mask & bit) != 0 ? what : 0;
	};
	take(KAOS_FS_SET_MODE, StatChange::Mode);
	take(KAOS_FS_SET_UID, StatChange::Uid);
	take(KAOS_FS_SET_GID, StatChange::Gid);
	take(KAOS_FS_SET_MODIFIED, StatChange::Modified);
	take(KAOS_FS_SET_CREATED, StatChange::Created);
	take(KAOS_FS_SET_ACCESSED, StatChange::Accessed);
	if (change.what == 0) {
		return {};
	}
	change.mode = c.mode;
	change.uid = c.uid;
	change.gid = c.gid;
	change.modified = c.modified;
	change.created = c.created;
	change.accessed = c.accessed;
	return drive([&] { return engine_.set_stat(node, change); });
}

FsStep Served::sync(fsserver::Ino /*node*/, bool /*data_only*/)
{
	// LLD-06.4 §4.6: one node's sync is the whole transaction's commit: the next one that begins,
	// for the one that is under way may have passed what this caller has written.
	if (call_ == 0) {
		return commit() ? FsStep{} : FsStep::fail(fsserver::kIoError);
	}
	u64& mine = waits_[call_].commit;
	if (mine == 0) {
		mine = begun_ + 1;
	}
	if (finished_ >= mine) {
		return failed_ >= mine ? FsStep::fail(fsserver::kIoError) : FsStep{};
	}
	if (dead_) {
		return FsStep::fail(fsserver::kIoError);
	}
	wanted_ = wanted_ || begun_ < mine;
	engine_.hurry();
	return FsStep::missed();
}

FsStep Served::preallocate(fsserver::Ino node, uint64_t offset, uint64_t length)
{
	return drive([&] { return engine_.preallocate(node, offset, length); });
}

FsStep Served::attr_info(fsserver::Ino node, std::string_view name, uint32_t& type, uint64_t& size)
{
	std::size_t got = 0;
	return drive([&] { return engine_.attr_read(node, name, 0, {}, type, size, got); });
}

FsStep Served::attr_read(fsserver::Ino node, std::string_view name, uint64_t offset,
                         std::span<uint8_t> to, uint32_t& type, uint64_t& size, uint32_t& count)
{
	std::size_t got = 0;
	const FsStep s =
	    drive([&] { return engine_.attr_read(node, name, offset, to, type, size, got); });
	count = uint32_t(got);
	return s;
}

FsStep Served::attr_write(fsserver::Ino node, std::string_view name, uint32_t type, uint64_t offset,
                          std::span<const uint8_t> from, bool truncate, uint32_t& count)
{
	const FsStep s =
	    drive([&] { return engine_.attr_write(node, name, type, offset, from, truncate); });
	count = s.done() ? uint32_t(from.size()) : 0;
	return s;
}

FsStep Served::attr_remove(fsserver::Ino node, std::string_view name)
{
	return drive([&] { return engine_.remove_attr(node, name); });
}

FsStep Served::attr_rename(fsserver::Ino node, std::string_view from, std::string_view to)
{
	uint32_t type = 0;
	std::string value;
	if (const FsStep s = drive([&] { return engine_.get_attr(node, from, type, value); });
	    !s.done()) {
		return s;
	}
	if (const FsStep s = drive([&] { return engine_.set_attr(node, to, type, bytes_of(value)); });
	    !s.done()) {
		return s;
	}
	return drive([&] { return engine_.remove_attr(node, from); });
}

FsStep Served::attr_list(fsserver::Ino node, uint64_t cookie, fsserver::AttrEntry& out)
{
	std::vector<AttrInfo> all;
	const FsStep s = drive([&] {
		all.clear();
		return engine_.list_attrs(node, all);
	});
	out = {};
	if (s.done() && cookie < all.size()) {
		out.name = all[cookie].name;
		out.type = all[cookie].type;
		out.size = all[cookie].size;
		out.next = cookie + 1;
	}
	return s;
}

FsStep Served::map(fsserver::Ino node, uint64_t offset, bool write, uint64_t& first,
                   uint64_t& bytes, uint64_t& memory)
{
	Inode n{};
	if (const FsStep s = drive([&] { return engine_.stat(node, n); }); !s.done()) {
		return s;
	}
	if ((n.mode & kModeType) != kModeFile) {
		return FsStep::fail((n.mode & kModeType) == kModeDir ? fsserver::kIsADirectory
		                                                     : fsserver::kBadValue);
	}
	if (write) {
		if (engine_.read_only()) {
			return FsStep::fail(fsserver::kReadOnlyDevice);
		}
		// Its bytes must be in pages.
		if (const FsStep s = drive([&] { return engine_.outline(node); }); !s.done()) {
			return s;
		}
		// There must be room for whatever is stored into them, for a store cannot be refused. It
		// is asked for the pages that are there, here, and for
		// each other one at its fault. A volume without any room says so at once.
		const u64 blocks = std::min((n.size + kPage - 1) / kPage, kMapRoom);
		if (!cache_.unstable(node)) {
			ops_before_ = engine_.ops(); // what was done so far may be done twice
			if (const FsStep s = room_to_expose(std::max(blocks, cache_.there(node))); !s.done()) {
				return s;
			}
		}
	}
	u64 first_page = 0, pages = 0;
	const u64 own = cache_.memory(node, offset / kPage, n.size, write, first_page, pages);
	memory = own != 0 ? host_.kernel->share(own, write) : 0;
	if (memory == 0) {
		return FsStep::fail(fsserver::kNoMemory);
	}
	first = first_page * kPage;
	bytes = pages * kPage;
	return {};
}

} // namespace kaos::kfs
