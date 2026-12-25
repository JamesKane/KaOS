// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The vfs (LLD-06.2 §3.6, §4.5, §4.10): who may talk to which volume, and what is mounted
// where. It serves three volumes itself, through the server library as any file system does:
// the root, whose directories are covered by what is mounted; `/dev`; and the boot image
// (LLD-06.7). One thread answers everything, and none of it waits for a disk.
#include "vfs.hpp"

#include <algorithm>
#include <cstdio>
#include <kaos/abi/rights.h>
#include <kaos/deviceclient/deviceclient.hpp>
#include <kaos/fs/protocol.h>
#include <kaos/fsserver/service.hpp>
#include <kaos/logclient/logclient.hpp>
#include <kaos/service/ask.hpp>
#include <kaos/service/protocol.h>
#include <kaos/service/service.hpp>
#include <memory>
#include <unordered_map>
#include <vector>

namespace kaos::vfs {

using fsserver::Answer;
using service::Ask;
using service::kcall;
using service::self;

namespace {

constexpr uint32_t kEvery =
    uint32_t{KAOS_VFS_SYSTEM} | KAOS_VFS_MAY_MOUNT | KAOS_VFS_BY_ID | KAOS_VFS_DEVICES;
constexpr uint8_t kPriority = 90;

// Two names of devices in order, a number in them by its value: disk 2 is before disk 10.
bool before(std::string_view a, std::string_view b)
{
	const auto digit = [](char c) { return c >= '0' && c <= '9'; };
	const auto digits = [&](std::string_view s, size_t from) {
		size_t end = from;
		while (end < s.size() && digit(s[end])) {
			end++;
		}
		return end - from;
	};
	size_t i = 0;
	while (i < a.size() && i < b.size() && a[i] == b[i]) {
		i++;
	}
	size_t number = i; // where the number that they differ in begins, if it is one
	while (number != 0 && digit(a[number - 1])) {
		number--;
	}
	const size_t in_a = digits(a, number), in_b = digits(b, number);
	return in_a != 0 && in_b != 0 && in_a != in_b ? in_a < in_b : a.substr(i) < b.substr(i);
}

} // namespace

bool Vfs::own(uint32_t id, fsserver::Volume& volume)
{
	Own& o = own_[id];
	o.volume = &volume;
	o.state.assign(fsserver::kStateBytes, 0);
	o.endpoint = kcall(KAOS_SYS_ENDPOINT_CREATE, 1024).r1;
	kaos_cap_info i{};
	if (o.endpoint == 0 ||
	    kcall(KAOS_SYS_CAP_INFO, o.endpoint, reinterpret_cast<uint64_t>(&i)).status != KAOS_OK) {
		return false;
	}
	o.koid = i.koid;
	o.core = std::make_unique<fsserver::Core>(volume, o.state, id);
	o.core->adopt();
	o.service = std::make_unique<fsserver::Service>(*o.core, volume, o.endpoint, me_);
	return o.service->watch(set_, kVolumeCookie + 2 * uint64_t{id});
}

// `at` in the root volume is covered by `directory` of `volume`.
bool Vfs::mount(std::string_view at, uint32_t volume, Ino directory, uint32_t rights)
{
	const Ino cover = root_.add(at, KAOS_MODE_DIR | 0555U);
	if (cover == 0) {
		return false;
	}
	const uint32_t id = next_mount_++;
	Own& r = own_[KAOS_VOLUME_ROOT];
	// COVER wants the directory as an export: one is made for the call, and given up.
	const Answer made = r.master(KAOS_FS_ROOT, {kAll, KAOS_FS_ROOT_NO_FLOOR, cover});
	if (made.tag != KAOS_FS_DONE) {
		return false;
	}
	const bool done = r.master(KAOS_FS_COVER, {1, id}, made.mint).tag == KAOS_FS_DONE;
	r.core->badge_gone(made.mint);
	if (done) {
		tell_mount(KAOS_FS_NOTE_MOUNTED,
		           {.id = id, .cover_volume = KAOS_VOLUME_ROOT, .cover = cover, .volume = volume},
		           at, false);
		mounts_.push_back({.id = id,
		                   .cover_volume = KAOS_VOLUME_ROOT,
		                   .cover = cover,
		                   .volume = volume,
		                   .directory = directory,
		                   .rights = rights});
	}
	return done;
}

// What `mount` did, for every mount of that volume.
void Vfs::unmount(uint32_t volume, bool lost)
{
	const Own& r = own_[KAOS_VOLUME_ROOT];
	for (size_t i = mounts_.size(); i-- != 0;) {
		const Mount m = mounts_[i];
		if (m.volume != volume) {
			continue;
		}
		const Answer made = r.master(KAOS_FS_ROOT, {kAll, KAOS_FS_ROOT_NO_FLOOR, m.cover});
		if (made.tag == KAOS_FS_DONE) {
			(void)r.master(KAOS_FS_COVER, {0, m.id}, made.mint);
			r.core->badge_gone(made.mint);
		}
		const std::string path = root_.path_of(m.cover);
		tell_mount(KAOS_FS_NOTE_UNMOUNTED, m, path, lost);
		(void)root_.take_away(path);
		mounts_.erase(mounts_.begin() + ptrdiff_t(i));
	}
}

void Vfs::say(uint32_t level, std::string_view text)
{
	(void)log_.write(me_, 3U << KAOS_LOG_FACILITY_SHIFT | level, {text.data(), text.size()});
}

// The answer to a call whose token was kept. Words are in me_.words already; `with` goes
// behind them, and is given up here.
void Vfs::reply(uint64_t token, uint64_t tag, uint32_t words, kaos_handle_t with) const
{
	if (with != 0) {
		me_.words[words] = with;
	}
	if (token != 0) {
		(void)kcall(KAOS_SYS_IPC_REPLY, token, tag,
		            kaos_meta(words + (with != 0 ? 1 : 0), with != 0 ? 1 : 0));
	}
	service::close(with);
}

// The text of `/dev/system/trusted` (LLD-05.1 §4.9): a line for each stream that reaches memory
// without a table that holds it, so its driver is trusted with that memory.
std::string Vfs::trusted() const
{
	std::string text;
	uint64_t at = 0;
	for (devices::TrustedRecord t; manager_.trusted(me_, at, t) == KAOS_DEV_DONE;) {
		char line[320];
		const kstd::StrView driver = t.driver(), path = t.path();
		const int n = std::snprintf(
		    line, sizeof line, "%.*s %.*s %#llx-%#llx%s%s pages=%llu\n",
		    driver.empty() ? 1 : int(driver.size()), driver.empty() ? "?" : driver.data(),
		    path.empty() ? 1 : int(path.size()), path.empty() ? "?" : path.data(),
		    static_cast<unsigned long long>(t.lowest), static_cast<unsigned long long>(t.highest),
		    t.live ? " live" : "", t.quarantined ? " quarantined" : "",
		    static_cast<unsigned long long>(t.pages));
		text.append(line, size_t(std::clamp(n, 0, int(sizeof line) - 1)));
		if (at == 0) {
			break;
		}
	}
	return text;
}

// `/dev` as the device_manager's LIST has it now: what is gone goes, what is new comes, and a
// node that stays keeps its number, so that a fid on it goes on.
void Vfs::list_devices()
{
	std::vector<std::pair<std::string, uint64_t>> now;
	std::unordered_map<uint32_t, std::string> raw; // the block devices themselves
	for (uint32_t round = 0; round < 8; round++) {
		now.clear();
		raw.clear();
		devices::Client::Cursor c;
		uint32_t tag = KAOS_DEV_DONE;
		for (devices::NodeRecord n; (tag = manager_.list(me_, c, n)) == KAOS_DEV_DONE;) {
			now.emplace_back(std::string(n.name().data(), n.name().size()), uint64_t{n.id} + 1);
			if (n.device_class == KAOS_DEVICE_BLOCK && now.back().first.ends_with("/raw")) {
				raw.emplace(n.id, now.back().first);
			}
		}
		if (tag == KAOS_DEV_NOT_FOUND) {
			break; // the end; NOT_READY: it changed meanwhile, from the start again
		}
	}
	std::vector<std::string> gone;
	dev_.each([&](const std::string& path, uint64_t tag) {
		for (const auto& [name, id] : now) {
			if (name == path && id == tag) {
				return;
			}
		}
		gone.push_back(path);
	});
	for (const std::string& path : gone) {
		(void)dev_.take_away(path);
	}
	for (const auto& [name, id] : now) {
		(void)dev_.add(name, KAOS_MODE_DEVICE | 0666U, id);
	}
	disk_order_.clear();
	for (const auto& [id, name] : raw) {
		disk_order_.push_back(id);
	}
	std::ranges::sort(disk_order_,
	                  [&](uint32_t a, uint32_t b) { return before(raw.at(a), raw.at(b)); });
	(void)dev_.text("system/trusted", trusted());
	// A disk that is new is looked at. One that has left may come back with its driver.
	std::vector<std::pair<uint32_t, std::string>> lost;
	for (const auto& [id, name] : disks_) {
		if (!raw.contains(id)) {
			lost.emplace_back(id, name);
		}
	}
	for (auto& [id, name] : lost) {
		disks_.erase(id);
		disk_away(id, std::move(name));
	}
	for (const auto& [id, name] : raw) {
		if (can_launch_ && !stopping_ && disks_.emplace(id, name).second) {
			look(id, name);
		}
	}
}

// 0, or which step failed: the code that the team ends with.
int Vfs::start()
{
	me_ = service::me();
	log_ = log::Writer(self().startup.slot(KAOS_SLOT_SYSLOG));
	set_ = kcall(KAOS_SYS_WAITSET_CREATE).r1;
	if (set_ == 0 || self().endpoint == 0 ||
	    kcall(KAOS_SYS_WAITSET_WATCH, set_, self().endpoint, KAOS_WS_READABLE, kMainCookie)
	            .status != KAOS_OK) {
		return 11;
	}
	// The boot image, where `init` granted it.
	const kaos_handle_t image = self().named("bootfs");
	kaos_cap_info i{};
	bool booted = false;
	if (image != 0 &&
	    kcall(KAOS_SYS_CAP_INFO, image, reinterpret_cast<uint64_t>(&i)).status == KAOS_OK) {
		const uint64_t at = kcall(KAOS_SYS_VM_MAP, self().startup.slot(KAOS_SLOT_DOMAIN), image, 0,
		                          i.aux0, 0, KAOS_PROT_READ)
		                        .r1;
		booted = at != 0 && boot_.open({reinterpret_cast<const uint8_t*>(at), i.aux0 * 4096},
		                               int64_t(service::now(*self().support)));
	}
	boot_.slice = [image](uint64_t first, uint64_t pages) {
		return kcall(KAOS_SYS_MEM, KAOS_MEM_OP_SLICE, image, first, pages,
		             uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_GRANT)
		    .r1;
	};
	if (!own(KAOS_VOLUME_ROOT, root_) || !own(KAOS_VOLUME_DEV, dev_)) {
		return 12;
	}
	own_[KAOS_VOLUME_DEV].service->other = device;
	own_[KAOS_VOLUME_DEV].service->other_self = this;
	if (!mount("dev", KAOS_VOLUME_DEV, dev_.root(), kAll)) {
		return 13;
	}
	boot_volume_ = booted && own(KAOS_VOLUME_BOOTFS, boot_);
	root_wanted();
	if (!open_launcher()) {
		return 14;
	}
	// The devices, and a bell for each change of their list.
	if (const kaos_handle_t manager = self().named("service:device_manager"); manager != 0) {
		manager_ = devices::Client(manager);
		devices_signal_ = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
		const kaos_sysret bell =
		    kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE, devices_signal_, 1);
		devices_bell_ = bell.r1;
		kaos_handle_t ringer = bell.r2;
		uint64_t generation = 0;
		if (bell.status == KAOS_OK &&
		    kcall(KAOS_SYS_WAITSET_WATCH, set_, devices_signal_, 1, kDevicesCookie).status ==
		        KAOS_OK) {
			(void)manager_.watch(me_, 1, ringer, generation);
		}
		service::close(ringer);
		list_devices();
	}
	return 0;
}

void Vfs::run()
{
	root_wait();
	bool more = true;     // of the main endpoint: what came before the watch
	bool results = false; // of the workers
	for (;;) {
		for (uint32_t i = 0; more && i < 16; i++) {
			const kaos_sysret r =
			    kaos_syscall_short(KAOS_SYS_IPC_RECV, self().endpoint, 1, 0, 0, 0);
			if (r.status != KAOS_OK) {
				more = r.status == KAOS_NO_MEMORY;
				break;
			}
			Ask ask(me_.words, r, KAOS_FS_BAD_REQUEST);
			answer(ask);
		}
		// A result is taken after the calls that came before it: a prober's report is one.
		if (!more && results) {
			results = false;
			take_results();
		}
		timers(service::now(*self().support));
		resume_notes();
		kaos_wait_event e[8]{};
		const kaos_sysret r = kcall(KAOS_SYS_WAITSET_WAIT, set_, reinterpret_cast<uint64_t>(e), 8,
		                            more || results ? 1 : next_timer());
		for (uint64_t i = 0; r.status == KAOS_OK && i < r.r1; i++) {
			const uint64_t cookie = e[i].cookie;
			if (cookie == kMainCookie) {
				more = true;
			} else if (cookie == kDevicesCookie) {
				(void)kcall(KAOS_SYS_SIGNAL_WAIT, devices_signal_, 1, 1);
				list_devices();
			} else if (cookie == kPostedCookie) {
				results = true;
			} else if (cookie == kStopCookie) {
				stopping();
			} else if (cookie >= kServerCookie) {
				ended(uint32_t(cookie - kServerCookie));
			} else if (cookie >= kVolumeCookie) {
				const uint64_t id = (cookie - kVolumeCookie) / 2;
				if (id < kOwn && own_[id].service != nullptr) {
					own_[id].service->fired(cookie);
				}
			}
		}
	}
}

// Who asks: a service by `init`'s badge may all; another has what SESSION gave it.
// NOTICES: 0: version; 1: slots; the client's page and a ringer. The answer: the vfs's region.
void Vfs::notices(Ask& ask, Client& c)
{
	constexpr size_t kPage = 4096;
	const uint64_t slots = ask.words[1];
	if (ask.count != 4 || ask.caps != 2 || slots < 16 || slots > KAOS_FS_NOTICE_SLOTS ||
	    (slots & (slots - 1)) != 0) {
		return ask.answer(KAOS_FS_BAD_REQUEST);
	}
	if (ask.words[0] != KAOS_FS_NOTICE_VERSION) {
		return ask.answer(KAOS_FS_UNSUPPORTED);
	}
	c.notes = std::make_unique<MountNotes>(); // one that was is ended, and its watch with it
	MountNotes& n = *c.notes;
	const size_t bytes = (fsserver::NoticeRing::bytes(slots) + kPage - 1) & ~(kPage - 1);
	if (!n.theirs.take(ask.got[0], kPage, KAOS_PROT_READ)) {
		c.notes.reset();
		return ask.answer(KAOS_FS_BAD_REQUEST);
	}
	kaos_handle_t view = 0;
	if (n.mine.make(bytes) && n.ring.open(n.mine.at, bytes, n.theirs.at, kPage, slots) &&
	    n.mine.seal()) {
		view = service::copy_for(n.mine.memory, false);
	}
	if (view == 0) {
		c.notes.reset();
		return ask.answer(KAOS_FS_NO_MEMORY);
	}
	n.ringer = ask.got[1];
	ask.got[1] = 0;
	ask.words[0] = slots;
	ask.give(KAOS_FS_DONE, view, 1);
}

// To all who watch the volumes. Mounted: `to` the new volume, `volume` and `directory` what it
// covers, the name its place in `/`. Unmounted: `fields` 1 if changes may be lost.
void Vfs::tell_mount(uint8_t opcode, const Mount& m, std::string_view name, bool lost)
{
	kaos_fs_notice n{};
	n.opcode = opcode;
	n.kind = KAOS_FS_NOTE_VOLUMES;
	n.fields = lost ? 1 : 0;
	n.directory = m.cover;
	n.to = m.volume;
	n.volume = m.cover_volume;
	while (!name.empty() && name.front() == '/') {
		name.remove_prefix(1);
	}
	for (auto& [badge, c] : clients_) {
		if (c.notes == nullptr || !c.notes->watching) {
			continue;
		}
		n.cookie = c.notes->cookie;
		if (c.notes->ring.put(n, name, m.cover_volume)) {
			(void)kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, c.notes->ringer);
		}
	}
}

// A ring that was full says so once its reader has made room.
void Vfs::resume_notes()
{
	for (auto& [badge, c] : clients_) {
		if (c.notes != nullptr && c.notes->ring.overflowed() &&
		    c.notes->ring.resume(KAOS_VOLUME_ROOT)) {
			(void)kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, c.notes->ringer);
		}
	}
}

Client* Vfs::client(uint64_t badge)
{
	if ((badge & KAOS_BADGE_INIT) != 0) {
		Client& c = clients_[badge];
		c.flags = kEvery;
		c.koid = badge; // no team's koid has that bit
		return &c;
	}
	const auto it = clients_.find(badge);
	return it == clients_.end() ? nullptr : &it->second;
}

void Vfs::answer(Ask& ask)
{
	if (ask.kernel) {
		(void)ask.take_token();
		if (ask.tag == KAOS_KMSG_BADGE_GONE) {
			if (const auto it = clients_.find(ask.badge); it != clients_.end()) {
				for (kaos_handle_t& h : it->second.sessions) {
					service::close(h); // the server hears of it when the client's copy goes too
				}
				for (auto& [volume, h] : it->second.others) {
					service::close(h);
				}
				clients_.erase(it);
			}
		}
		return;
	}
	if ((ask.badge & kReportBadge) != 0 && (ask.badge & (KAOS_BADGE_INIT | kClientBadge)) == 0) {
		return report(ask);
	}
	Client* const c = client(ask.badge);
	if (c == nullptr) {
		return ask.answer(KAOS_FS_NOT_ALLOWED);
	}
	const uint32_t words = ask.count - ask.caps;
	switch (ask.tag) {
	case KAOS_VFS_PROBE:
		ask.words[0] = KAOS_FS_VERSION;
		return ask.answer(KAOS_FS_DONE, 1);
	case KAOS_VFS_SESSION: {
		// For a team that the caller starts: never more than the caller has itself.
		const auto flags = uint32_t(ask.words[0]);
		if (words != 2 || (flags & ~c->flags) != 0) {
			return ask.answer(words != 2 ? KAOS_FS_BAD_REQUEST : KAOS_FS_NOT_ALLOWED);
		}
		const uint64_t value = kClientBadge | next_client_++;
		const kaos_handle_t badge = kcall(KAOS_SYS_BADGE_MINT, self().endpoint, value).r1;
		if (badge == 0) {
			return ask.answer(KAOS_FS_NO_MEMORY);
		}
		clients_[value] = {
		    .koid = ask.words[1], .flags = flags, .sessions = {}, .others = {}, .notes = {}};
		return ask.give(KAOS_FS_DONE, badge, 0); // if it does not arrive, BADGE_GONE comes
	}
	case KAOS_VFS_CONNECT:
		return words == 1 ? connect(ask, *c) : ask.answer(KAOS_FS_BAD_REQUEST);
	case KAOS_VFS_NAMESPACE:
		if ((ask.badge & KAOS_BADGE_INIT) == 0) {
			return ask.answer(KAOS_FS_NOT_ALLOWED);
		}
		return name_space(ask);
	case KAOS_VFS_CROSS:
		return words == 1 && ask.caps == 1 ? cross(ask) : ask.answer(KAOS_FS_BAD_REQUEST);
	case KAOS_VFS_UP:
		return words == 1 || words == 2 ? up(ask, *c, words == 2 ? ask.words[1] : 0)
		                                : ask.answer(KAOS_FS_BAD_REQUEST);
	case KAOS_VFS_VOLUMES:
		return words == 1 ? volumes(ask) : ask.answer(KAOS_FS_BAD_REQUEST);
	case KAOS_VFS_NOTICES:
		return notices(ask, *c);
	case KAOS_VFS_WATCH_MOUNTS:
		// 0: a cookie. The ring comes first.
		if (words != 1 || ask.caps != 0 || c->notes == nullptr) {
			return ask.answer(KAOS_FS_BAD_REQUEST);
		}
		c->notes->watching = true;
		c->notes->cookie = ask.words[0];
		return ask.answer(KAOS_FS_DONE);
	case KAOS_VFS_MOUNT:
	case KAOS_VFS_UNMOUNT:
	case KAOS_VFS_DISKS:
		if ((c->flags & KAOS_VFS_MAY_MOUNT) == 0) {
			return ask.answer(KAOS_FS_NOT_ALLOWED);
		}
		if (ask.caps != 0 || words == 0 || words > 2 || stopping_) {
			return ask.answer(stopping_ ? KAOS_FS_NOT_READY : KAOS_FS_BAD_REQUEST);
		}
		ask.words[1] = words == 2 ? ask.words[1] : 0;
		return ask.tag == KAOS_VFS_MOUNT     ? mount_call(ask)
		       : ask.tag == KAOS_VFS_UNMOUNT ? unmount_call(ask)
		                                     : disks(ask);
	default:
		return ask.answer(KAOS_FS_BAD_REQUEST);
	}
}

// The caller's own session with a volume's server: the same one each time.
void Vfs::connect(Ask& ask, Client& c)
{
	const uint64_t volume = ask.words[0];
	if (volume >= kOwn && volume <= UINT32_MAX) {
		return connect_other(ask, c, uint32_t(volume));
	}
	if (volume == 0 || volume >= kOwn || own_[volume].core == nullptr) {
		return ask.answer(KAOS_FS_NOT_FOUND);
	}
	if (volume == KAOS_VOLUME_DEV && (c.flags & KAOS_VFS_DEVICES) == 0) {
		return ask.answer(KAOS_FS_NOT_ALLOWED);
	}
	kaos_handle_t& mine = c.sessions[volume];
	if (mine == 0) {
		const uint32_t flags = ((c.flags & KAOS_VFS_SYSTEM) != 0 ? fsserver::kSessionSystem : 0U) |
		                       ((c.flags & KAOS_VFS_BY_ID) != 0 ? fsserver::kSessionById : 0U);
		const Own& o = own_[volume];
		mine = o.mint(o.master(KAOS_FS_SESSION, {flags, c.koid}));
		if (mine == 0) {
			return ask.answer(KAOS_FS_NO_MEMORY);
		}
	}
	const kaos_handle_t copy = copy_of(mine);
	if (copy == 0) {
		return ask.answer(KAOS_FS_NO_MEMORY);
	}
	ask.give(KAOS_FS_DONE, copy, 0);
}

// The system's namespace is one mount: `/` is the root volume. 0: next; 1: rights, and flags
// above them; 2: volume; 3: the path's length, and the path; an export of the directory.
void Vfs::name_space(Ask& ask) const
{
	if (ask.count != 1 || ask.words[0] != 0) {
		return ask.answer(ask.count != 1 ? KAOS_FS_BAD_REQUEST : KAOS_FS_NOT_FOUND);
	}
	const Own& r = own_[KAOS_VOLUME_ROOT];
	const kaos_handle_t root = r.mint(r.master(KAOS_FS_ROOT, {kAll, KAOS_FS_ROOT_NO_FLOOR, 0}));
	if (root == 0) {
		return ask.answer(KAOS_FS_NO_MEMORY);
	}
	ask.words[0] = 0;
	ask.words[1] = kAll;
	ask.words[2] = KAOS_VOLUME_ROOT;
	ask.words[3] = 1;
	ask.words[4] = '/';
	ask.give(KAOS_FS_DONE, root, 5);
}

// The proof is an export of the covered directory, which only a walk to it gives.
void Vfs::cross(Ask& ask)
{
	const Mount* m = nullptr;
	for (const Mount& each : mounts_) {
		if (each.id == ask.words[0]) {
			m = &each;
		}
	}
	kaos_cap_info i{};
	if (m == nullptr ||
	    kcall(KAOS_SYS_CAP_INFO, ask.got[0], reinterpret_cast<uint64_t>(&i)).status != KAOS_OK ||
	    i.kind != KAOS_KIND_BADGE || i.aux0 != own_[m->cover_volume].koid) {
		return ask.answer(m == nullptr ? KAOS_FS_NOT_FOUND : KAOS_FS_NOT_ALLOWED);
	}
	const Answer what = own_[m->cover_volume].master(KAOS_FS_IDENTIFY, {}, i.aux1);
	if (what.tag != KAOS_FS_DONE || what.count < 2 || what.words[1] != m->cover) {
		return ask.answer(KAOS_FS_NOT_ALLOWED);
	}
	if (m->volume >= kOwn) {
		return cross_other(ask, *m);
	}
	// The directory that is seen there is the floor of what comes from it: `..` at it is UP.
	const Own& o = own_[m->volume];
	const kaos_handle_t there = o.mint(o.master(KAOS_FS_ROOT, {m->rights, 0, m->directory}));
	if (there == 0) {
		return ask.answer(KAOS_FS_NO_MEMORY);
	}
	ask.words[0] = m->volume;
	ask.words[1] = m->directory;
	ask.give(KAOS_FS_DONE, there, 2);
}

// From a mounted directory to the one that it covers.
// `nth`: a volume may cover several directories, as the one with the system does.
void Vfs::up(Ask& ask, const Client& c, uint64_t nth)
{
	if ((c.flags & KAOS_VFS_SYSTEM) == 0) {
		return ask.answer(KAOS_FS_NOT_ALLOWED);
	}
	for (const Mount& m : mounts_) {
		if (m.volume != ask.words[0] || nth-- != 0) {
			continue;
		}
		const Own& o = own_[m.cover_volume];
		const kaos_handle_t cover =
		    o.mint(o.master(KAOS_FS_ROOT, {kAll, KAOS_FS_ROOT_NO_FLOOR, m.cover}));
		if (cover == 0) {
			return ask.answer(KAOS_FS_NO_MEMORY);
		}
		ask.words[0] = m.cover_volume;
		return ask.give(KAOS_FS_DONE, cover, 1);
	}
	ask.answer(KAOS_FS_NOT_FOUND); // the root: there is nothing above it
}

// 0: next, 0 at the end; 1: volume; 2: the id of its mount; then its kaos_fs_info.
void Vfs::volumes(Ask& ask)
{
	const auto there = [&](uint64_t id) {
		const Remote* const r = remote(id);
		return id < kOwn ? own_[id].core != nullptr : r != nullptr && r->mount != 0;
	};
	const uint64_t end = kOwn + remotes_.size();
	uint64_t at = ask.words[0] == 0 ? 1 : ask.words[0];
	while (at < end && !there(at)) {
		at++;
	}
	if (at >= end) {
		return ask.answer(KAOS_FS_NOT_FOUND);
	}
	uint64_t next = at + 1;
	while (next < end && !there(next)) {
		next++;
	}
	kaos_fs_info info{};
	if (at < kOwn) {
		(void)own_[at].volume->info(info);
	} else {
		// What the vfs knows by itself: the rest is the server's INFO, for one who has a fid.
		const Remote& r = *remote(at);
		const size_t size = std::min(r.label.name.size(), sizeof info.volume_name - 1);
		std::copy_n(r.label.name.data(), size, info.volume_name);
	}
	info.volume = uint32_t(at);
	uint32_t mount = 0;
	for (const Mount& m : mounts_) {
		mount = m.volume == at && mount == 0 ? m.id : mount;
	}
	ask.words[0] = next < end ? next : 0;
	ask.words[1] = at;
	ask.words[2] = mount;
	__builtin_memcpy(&ask.words[3], &info, sizeof info);
	ask.answer(KAOS_FS_DONE, 3 + sizeof info / 8);
}

// DEVICE, on `/dev`'s endpoint: 0: a fid of the caller's session; 1: access. The answer is the
// device's class and the driver's badge, with no more access than the fid's rights allow.
bool Vfs::device(void* self_, Ask& ask)
{
	if (ask.tag != KAOS_VFS_DEVICE) {
		return false;
	}
	auto& v = *static_cast<Vfs*>(self_);
	Ino node = 0;
	uint32_t rights = 0;
	uint64_t id = 0;
	const auto access = uint32_t(ask.words[1]);
	if (ask.count != 2 || ask.caps != 0 || (access & ~uint32_t{KAOS_ACCESS_ALL}) != 0 ||
	    access == 0) {
		ask.answer(KAOS_FS_BAD_REQUEST);
	} else if (!v.own_[KAOS_VOLUME_DEV].core->peek(ask.badge, ask.words[0], node, rights) ||
	           !v.dev_.tag(node, id) || id == 0) {
		ask.answer(KAOS_FS_NOT_FOUND);
#if !defined(KAOS_VFS_FLAW_DEVICE_RIGHTS)
	} else if (((access & KAOS_ACCESS_READ) != 0 && (rights & KAOS_FS_READ) == 0) ||
	           ((access & (uint32_t{KAOS_ACCESS_WRITE} | KAOS_ACCESS_CONTROL)) != 0 &&
	            (rights & KAOS_FS_WRITE) == 0)) {
		ask.answer(KAOS_FS_NOT_ALLOWED);
#endif
	} else {
		kaos_handle_t driver = 0;
		devices::NodeRecord n;
		const std::string name = v.dev_.path_of(node);
		uint32_t tag = v.manager_.find(v.me_, kstd::StrView(name.data(), name.size()), n);
		if (tag == KAOS_DEV_DONE && uint64_t{n.id} + 1 == id) {
			tag = v.manager_.open(v.me_, n.id, access, driver);
		} else if (tag == KAOS_DEV_DONE) {
			tag = KAOS_DEV_NOT_FOUND; // another device has the name by now
		}
		if (tag != KAOS_DEV_DONE) {
			ask.answer(tag); // the two protocols share these tags
		} else {
			ask.words[0] = n.device_class;
			ask.give(KAOS_FS_DONE, driver, 1);
		}
	}
	return true;
}

namespace {

Vfs* g_vfs;
kaos_handle_t g_started; // raised with 1 << 0 when `/system` is there, or 1 << (1 + step)

// All of it is one thread's: the library's objects keep that thread's message words.
void serve(uint64_t /*argument*/)
{
	const int failed = g_vfs->start();
	if (failed == 0) {
		g_vfs->run(); // for good; it raises the first bit when `/system` is there
	}
	(void)kcall(KAOS_SYS_SIGNAL_RAISE, g_started, uint64_t{1} << (uint32_t(failed - 9) & 7U));
	(void)kcall(KAOS_SYS_SIGNAL_WAIT, g_started, uint64_t{1} << 63); // for good
}

} // namespace

} // namespace kaos::vfs

int kaos::service::service_main()
{
	vfs::g_started = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	static vfs::Vfs server(vfs::g_started);
	vfs::g_vfs = &server;
	if (vfs::g_started == 0 || !spawn(vfs::serve, 0, vfs::kPriority, "vfs.main")) {
		return 2;
	}
	const kaos_sysret r = kcall(KAOS_SYS_SIGNAL_WAIT, vfs::g_started, 0xFF);
	if (r.status != KAOS_OK || r.r1 != 1) {
		return 10 + __builtin_ctzll(r.r1 | 1ULL << 62);
	}
	// The first thread waits for `init`'s STOP, and then for the servers of the volumes (§4.14).
	ready();
	wait_for_stop();
	server.stop();
	return 0;
}
