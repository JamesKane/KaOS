// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The vfs (LLD-06.2 §3.6, §4.5, §4.10): who may talk to which volume, and what is mounted
// where. It serves three volumes itself, through the server library as any file system does:
// the root, whose directories are covered by what is mounted; `/dev`; and the boot image
// (LLD-06.7). One thread answers everything, and none of it waits for a disk.
#include "bootfs.hpp"
#include "tree.hpp"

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
using fsserver::Ino;
using service::Ask;
using service::kcall;
using service::self;

namespace {

constexpr uint32_t kAll = KAOS_FS_RIGHTS & ~uint32_t{KAOS_FS_APPEND_ONLY};
constexpr uint32_t kEvery =
    uint32_t{KAOS_VFS_SYSTEM} | KAOS_VFS_MAY_MOUNT | KAOS_VFS_BY_ID | KAOS_VFS_DEVICES;
constexpr uint64_t kClientBadge = uint64_t{1} << 62; // one that SESSION minted
constexpr uint64_t kMainCookie = 1, kDevicesCookie = 2, kVolumeCookie = 16; // + 2 * volume
constexpr uint8_t kPriority = 90;
constexpr uint32_t kOwn = KAOS_VOLUME_FIRST_DISK; // volumes 1 to 3 are the vfs's own

// One of the vfs's own volumes: the library's core and transport over it, on an endpoint of its
// own.
struct Own {
	fsserver::Volume* volume = nullptr;
	std::vector<uint8_t> state;
	std::unique_ptr<fsserver::Core> core;
	std::unique_ptr<fsserver::Service> service;
	kaos_handle_t endpoint = 0;
	uint64_t koid = 0;

	Answer master(uint64_t tag, std::initializer_list<uint64_t> words, uint64_t given = 0) const
	{
		const std::vector<uint64_t> w(words);
		return core->call({.badge = KAOS_FS_BADGE_MASTER,
		                   .tag = tag,
		                   .words = w,
		                   .text = {},
		                   .own_badge = given != 0,
		                   .given = given});
	}
	// A badge for what a master call made. 0: there was no memory for it.
	kaos_handle_t mint(const Answer& a) const
	{
		if (a.tag != KAOS_FS_DONE || a.mint == 0) {
			return 0;
		}
		const kaos_handle_t h = service->mint(a.mint);
		if (h == 0) {
			core->badge_gone(a.mint);
		}
		return h;
	}
};

struct Mount {
	uint32_t id = 0;
	uint32_t cover_volume = 0;
	Ino cover = 0; // the directory that is covered
	uint32_t volume = 0;
	Ino directory = 0; // what is seen in its place
	uint32_t rights = 0;
};

struct Client {
	uint64_t koid = 0;
	uint32_t flags = 0;
	kaos_handle_t sessions[kOwn]{}; // with each volume, once asked for
};

class Vfs
{
  public:
	int start();
	void run();

  private:
	bool own(uint32_t id, fsserver::Volume& volume);
	bool mount(std::string_view at, uint32_t volume, Ino directory, uint32_t rights);
	void list_devices();
	void answer(Ask& ask);
	Client* client(uint64_t badge);
	void connect(Ask& ask, Client& c);
	void name_space(Ask& ask) const;
	void cross(Ask& ask);
	void up(Ask& ask, const Client& c);
	void volumes(Ask& ask);
	static bool device(void* self_, Ask& ask);

	Caller me_;
	kaos_handle_t set_ = 0, devices_signal_ = 0, devices_bell_ = 0;
	TreeVolume root_{"root", 0}, dev_{"dev", 0};
	BootVolume boot_;
	Own own_[kOwn];
	std::vector<Mount> mounts_;
	std::unordered_map<uint64_t, Client> clients_;
	uint64_t next_client_ = 1;
	devices::Client manager_;
	log::Writer log_;
};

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
	const auto id = uint32_t(mounts_.size() + 1);
	Own& r = own_[KAOS_VOLUME_ROOT];
	// COVER wants the directory as an export: one is made for the call, and given up.
	const Answer made = r.master(KAOS_FS_ROOT, {kAll, KAOS_FS_ROOT_NO_FLOOR, cover});
	if (made.tag != KAOS_FS_DONE) {
		return false;
	}
	const bool done = r.master(KAOS_FS_COVER, {1, id}, made.mint).tag == KAOS_FS_DONE;
	r.core->badge_gone(made.mint);
	if (done) {
		mounts_.push_back({.id = id,
		                   .cover_volume = KAOS_VOLUME_ROOT,
		                   .cover = cover,
		                   .volume = volume,
		                   .directory = directory,
		                   .rights = rights});
	}
	return done;
}

// `/dev` as the device_manager's LIST has it now: what is gone goes, what is new comes, and a
// node that stays keeps its number, so that a fid on it goes on.
void Vfs::list_devices()
{
	std::vector<std::pair<std::string, uint64_t>> now;
	for (uint32_t round = 0; round < 8; round++) {
		now.clear();
		devices::Client::Cursor c;
		uint32_t tag = KAOS_DEV_DONE;
		for (devices::NodeRecord n; (tag = manager_.list(me_, c, n)) == KAOS_DEV_DONE;) {
			now.emplace_back(std::string(n.name().data(), n.name().size()), uint64_t{n.id} + 1);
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
	if (!own(KAOS_VOLUME_ROOT, root_) || !own(KAOS_VOLUME_DEV, dev_)) {
		return 12;
	}
	own_[KAOS_VOLUME_DEV].service->other = device;
	own_[KAOS_VOLUME_DEV].service->other_self = this;
	if (!mount("dev", KAOS_VOLUME_DEV, dev_.root(), kAll)) {
		return 13;
	}
	if (booted && own(KAOS_VOLUME_BOOTFS, boot_)) {
		// Without a disk `/system` is the image's directory of that name (LLD-06.7 §4).
		Ino system = 0;
		if (boot_.lookup(boot_.root(), "system", system).done()) {
			(void)mount("system", KAOS_VOLUME_BOOTFS, system, kAll);
			(void)log_.write(me_, 3U << KAOS_LOG_FACILITY_SHIFT | 5U,
			                 "/system is the boot image: no volume of a disk is mounted");
		}
	} else {
		(void)log_.write(me_, 3U << KAOS_LOG_FACILITY_SHIFT | 3U,
		                 "the boot image is no volume: there is no /system");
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
	bool more = true; // of the main endpoint: what came before the watch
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
		kaos_wait_event e[8]{};
		const kaos_sysret r =
		    kcall(KAOS_SYS_WAITSET_WAIT, set_, reinterpret_cast<uint64_t>(e), 8, more ? 1 : 0);
		for (uint64_t i = 0; r.status == KAOS_OK && i < r.r1; i++) {
			const uint64_t cookie = e[i].cookie;
			if (cookie == kMainCookie) {
				more = true;
			} else if (cookie == kDevicesCookie) {
				(void)kcall(KAOS_SYS_SIGNAL_WAIT, devices_signal_, 1, 1);
				list_devices();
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
				clients_.erase(it);
			}
		}
		return;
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
		clients_[value] = {.koid = ask.words[1], .flags = flags, .sessions = {}};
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
		return words == 1 ? up(ask, *c) : ask.answer(KAOS_FS_BAD_REQUEST);
	case KAOS_VFS_VOLUMES:
		return words == 1 ? volumes(ask) : ask.answer(KAOS_FS_BAD_REQUEST);
	case KAOS_VFS_MOUNT:
	case KAOS_VFS_UNMOUNT:
	case KAOS_VFS_DISKS:
		// Volumes on disks come with their server (P2.kfsserver).
		return ask.answer((c->flags & KAOS_VFS_MAY_MOUNT) != 0 ? KAOS_FS_UNSUPPORTED
		                                                       : KAOS_FS_NOT_ALLOWED);
	default:
		return ask.answer(KAOS_FS_BAD_REQUEST);
	}
}

// The caller's own session with a volume's server: the same one each time.
void Vfs::connect(Ask& ask, Client& c)
{
	const uint64_t volume = ask.words[0];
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
	kaos_cap_info i{};
	(void)kcall(KAOS_SYS_CAP_INFO, mine, reinterpret_cast<uint64_t>(&i));
	const kaos_handle_t copy = kcall(KAOS_SYS_CAP_COPY, mine, i.rights).r1;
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
void Vfs::up(Ask& ask, const Client& c)
{
	if ((c.flags & KAOS_VFS_SYSTEM) == 0) {
		return ask.answer(KAOS_FS_NOT_ALLOWED);
	}
	for (const Mount& m : mounts_) {
		if (m.volume != ask.words[0]) {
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
	uint64_t at = ask.words[0] == 0 ? 1 : ask.words[0];
	while (at < kOwn && own_[at].core == nullptr) {
		at++;
	}
	if (at >= kOwn) {
		return ask.answer(KAOS_FS_NOT_FOUND);
	}
	uint64_t next = at + 1;
	while (next < kOwn && own_[next].core == nullptr) {
		next++;
	}
	kaos_fs_info info{};
	(void)own_[at].volume->info(info);
	info.volume = uint32_t(at);
	uint32_t mount = 0;
	for (const Mount& m : mounts_) {
		mount = m.volume == at && mount == 0 ? m.id : mount;
	}
	ask.words[0] = next < kOwn ? next : 0;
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

Vfs* g_vfs;
kaos_handle_t g_started; // raised with 1 << 0 when it serves, or 1 << (1 + step) at a failure

// All of it is one thread's: the library's objects keep that thread's message words.
void serve(uint64_t /*argument*/)
{
	const int failed = g_vfs->start();
	const auto bit = uint32_t(failed == 0 ? 0 : failed - 9);
	(void)kcall(KAOS_SYS_SIGNAL_RAISE, g_started, uint64_t{1} << bit);
	if (failed == 0) {
		g_vfs->run();
	}
	(void)kcall(KAOS_SYS_SIGNAL_WAIT, g_started, uint64_t{1} << 63); // for good
}

} // namespace

} // namespace kaos::vfs

int kaos::service::service_main()
{
	static vfs::Vfs server;
	vfs::g_vfs = &server;
	vfs::g_started = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	if (vfs::g_started == 0 || !spawn(vfs::serve, 0, vfs::kPriority, "vfs.main")) {
		return 2;
	}
	const kaos_sysret r = kcall(KAOS_SYS_SIGNAL_WAIT, vfs::g_started, 0xFF);
	if (r.status != KAOS_OK || r.r1 != 1) {
		return 10 + __builtin_ctzll(r.r1 | 1ULL << 62);
	}
	// The first thread waits for `init`'s STOP; nothing is lost by an end, for no volume here
	// can be written.
	ready();
	wait_for_stop();
	return 0;
}
