// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The vfs's tables (LLD-06.2 §4.5, §4.10 to §4.14). All of them belong to the one thread that
// answers. What has to wait for a disk, for the loader or for a file system's server is a job
// of a worker, and comes back as a result that the answering thread takes.
#pragma once

#include "bootfs.hpp"
#include "tree.hpp"

#include <deque>
#include <functional>
#include <kaos/deviceclient/deviceclient.hpp>
#include <kaos/fs/protocol.h>
#include <kaos/fsserver/notices.hpp>
#include <kaos/fsserver/service.hpp>
#include <kaos/launch/launch.hpp>
#include <kaos/logclient/logclient.hpp>
#include <kaos/service/ask.hpp>
#include <kaos/service/lock.hpp>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace kaos::vfs {

using fsserver::Ino;

inline constexpr uint32_t kAll = KAOS_FS_RIGHTS & ~uint32_t{KAOS_FS_APPEND_ONLY};
inline constexpr uint32_t kOwn = KAOS_VOLUME_FIRST_DISK;    // volumes 1 to 3 are the vfs's own
inline constexpr uint64_t kClientBadge = uint64_t{1} << 62; // one that SESSION minted
// A badge to report on: bits 56 and up say whose, the low half which, and bits 32 and up the
// number of its start.
inline constexpr uint64_t kReportBadge = uint64_t{1} << 61;
inline constexpr uint64_t kReportProber = 1, kReportServer = 2;
inline constexpr uint64_t kMainCookie = 1, kDevicesCookie = 2, kPostedCookie = 3, kStopCookie = 4,
                          kVolumeCookie = 16, // + 2 * volume, for the vfs's own
    kServerCookie = 1 << 16;                  // + volume: its server has ended
inline constexpr uint64_t kSecond = 1'000'000'000;
inline constexpr uint64_t kProbeTime = 10 * kSecond, kProberTime = 5 * kSecond,
                          kCallTime = 5 * kSecond, kStartTime = 60 * kSecond,
                          kServerStop = 8 * kSecond, kEndsWindow = 60 * kSecond;
inline constexpr uint64_t kBootWait = 30 * kSecond; // for the disk with the system
// A disk whose driver has ended has so long to come back.
inline constexpr uint64_t kDiskAway = 30 * kSecond;
// By flag: when one is there, others whose drivers started with it have so long to come too.
inline constexpr uint64_t kRootSettle = 300'000'000;
// One part in so many of the memory is for the servers' caches. It becomes a half when they hear
// that memory is short (D-171); until then what they have is lost for programs.
inline constexpr uint64_t kCachePart = 8;
inline constexpr uint32_t kWorkers = 4, kProbeMisses = 3, kEndsMax = 3;

// One of the vfs's own volumes: the library's core and transport over it, on an endpoint of its
// own.
struct Own {
	fsserver::Volume* volume = nullptr;
	std::vector<uint8_t> state;
	std::unique_ptr<fsserver::Core> core;
	std::unique_ptr<fsserver::Service> service;
	kaos_handle_t endpoint = 0;
	uint64_t koid = 0;

	fsserver::Answer master(uint64_t tag, std::initializer_list<uint64_t> words,
	                        uint64_t given = 0) const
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
	kaos_handle_t mint(const fsserver::Answer& a) const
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
	Ino directory = 0; // what is seen in its place; 0: the volume's root
	uint32_t rights = 0;
};

// A client's ring of notices of the volumes (LLD-06.6 §3.1).
struct MountNotes {
	service::Mapped mine, theirs;
	kaos_handle_t ringer = 0;
	fsserver::NoticeRing ring;
	bool watching = false;
	uint64_t cookie = 0;
	~MountNotes()
	{
		ring.close();
		mine.drop();
		theirs.drop();
		service::close(ringer);
	}
};

struct Client {
	uint64_t koid = 0;
	uint32_t flags = 0;
	kaos_handle_t sessions[kOwn]{};                     // with each volume, once asked for
	std::unordered_map<uint32_t, kaos_handle_t> others; // with the volumes of disks
	std::unique_ptr<MountNotes> notes;
};

// What a prober or a server says of a volume.
struct Label {
	uint32_t flags = 0;
	uint8_t uuid[16]{};
	std::string name;
};

// A partition, or a disk that has no table.
struct Part {
	uint32_t device = 0; // LLD-05.1's node id of the disk
	uint32_t number = 0; // 0: the whole disk
	uint64_t first = 0, count = 0;
	uint8_t type[16]{}, unique[16]{};
	std::string table_name;
	kaos_handle_t range = 0; // the driver's badge for these blocks alone
	uint32_t state = KAOS_VFS_PART_NEW;
	bool answered = false; // a prober has said that it is its own
	uint32_t server = 0;   // which file system: a place in kServers
	uint32_t probes = 0;   // counts them: what an older one says is not listened to
	Label label;
	uint32_t volume = 0;
};

// A disk that has left the list with its driver. The driver may come back, and then it is the
// disk of this name again, with a new number (LLD-05.5 §4.7).
struct Away {
	uint32_t device = 0;
	std::string name;
	uint64_t until = 0;
};

// A volume of a disk, and its server.
struct Remote {
	enum class State : uint8_t { Starting, Serving, Waiting, Stopping, Gone };
	uint32_t id = 0, part = 0, mount = 0;
	State state = State::Starting;
	std::string name; // in `/`
	Label label;
	kaos_handle_t endpoint = 0, master = 0, memory = 0, control = 0;
	launch::Team team;
	uint32_t start_number = 0, misses = 0, ends = 0;
	uint64_t ended[kEndsMax]{}; // when, the newest first
	uint64_t start_by = 0, start_at = 0, probe_at = 0;
	bool not_root = false;   // it was asked for `/system` and has none
	bool asked = false;      // a PROBE is on its way
	uint64_t stop_token = 0; // UNMOUNT's caller
};

// A handle of the same object with the same rights. 0: there is no memory for it.
inline kaos_handle_t copy_of(kaos_handle_t h)
{
	kaos_cap_info i{};
	if (h == 0 ||
	    service::kcall(KAOS_SYS_CAP_INFO, h, reinterpret_cast<uint64_t>(&i)).status != KAOS_OK) {
		return 0;
	}
	return service::kcall(KAOS_SYS_CAP_COPY, h, i.rights).r1;
}

class Vfs
{
  public:
	explicit Vfs(kaos_handle_t started) : started_(started) {} // raised with 1: `/system` is there
	int start();
	void run();
	void stop(); // from the first thread: the servers are told, and then this returns

  private:
	using Job = std::function<void(const Caller&)>;
	using Result = std::function<void()>;

	bool own(uint32_t id, fsserver::Volume& volume);
	bool mount(std::string_view at, uint32_t volume, Ino directory, uint32_t rights);
	void unmount(uint32_t volume, bool lost = false);
	// NOTICES and WATCH_MOUNTS; what a mount or its end tells (LLD-06.6).
	void notices(service::Ask& ask, Client& c);
	void tell_mount(uint8_t opcode, const Mount& m, std::string_view name, bool lost);
	void resume_notes();
	void list_devices();
	std::string trusted() const;
	void answer(service::Ask& ask);
	Client* client(uint64_t badge);
	void connect(service::Ask& ask, Client& c);
	void name_space(service::Ask& ask) const;
	void cross(service::Ask& ask);
	void up(service::Ask& ask, const Client& c, uint64_t nth);
	void volumes(service::Ask& ask);
	static bool device(void* self_, service::Ask& ask);
	void say(uint32_t level, std::string_view text);
	void reply(uint64_t token, uint64_t tag, uint32_t words = 0, kaos_handle_t with = 0) const;

	// disks.cpp
	bool open_launcher();
	static void work(uint64_t self_);
	void post(Job job);
	void result(Result r);
	void take_results();
	void look(uint32_t device, std::string name);
	void disk_gone(uint32_t device);
	void disk_away(uint32_t device, std::string name);
	bool disk_back(const Away& a, uint32_t device, std::vector<Part>& found);
	bool away(uint32_t device) const;
	void range_again(service::Ask& ask, uint64_t index, uint32_t number);
	void probe(uint32_t part, uint32_t server);
	void probed(uint32_t part, uint32_t server);
	bool mount_part(uint32_t part);
	void start_server(Remote& r);
	void serving(Remote& r, const Label& label);
	void ended(uint32_t volume);
	void failed(Remote& r);
	void drop(Remote& r, uint32_t part_state, const char* why);
	void stop_server(Remote& r, bool even_if, uint64_t token);
	void ask(Remote& r);
	void timers(uint64_t now);
	uint64_t next_timer() const;
	void report(service::Ask& ask);
	void connect_other(service::Ask& ask, Client& c, uint32_t volume);
	void cross_other(service::Ask& ask, const Mount& m);
	void mount_call(service::Ask& ask);
	void unmount_call(service::Ask& ask);
	void disks(service::Ask& ask);
	void stopping();
	Remote* remote(uint64_t volume);
	uint64_t launch(const Caller& me, const char* image, const char* argument,
	                const launch::Grant* grants, uint32_t count, launch::Team& team);

	// root.cpp
	enum class RootWant : uint8_t { None, Flag, Uuid };
	void root_wanted();
	uint64_t share() const;
	bool is_root(const Remote& r) const;
	Remote* first_root(bool late);
	void root_look(uint64_t now, bool late);
	void ask_root(Remote& r);
	void root_lost();
	void root_wait();
	void root_timers(uint64_t now);
	void system_from_boot(uint32_t level, const char* why);
	void system_is_there();

	RootWant root_want_ = RootWant::None;
	uint8_t root_uuid_[16]{};
	uint64_t root_wait_ = kBootWait, root_by_ = 0, root_say_at_ = 0, root_settled_ = 0;
	uint32_t root_volume_ = 0;   // the one that is asked, and then the one that it is
	bool root_settling_ = false; // until root_settled_
	bool root_late_ = false;     // the time is over: what is there now is the choice
	bool system_there_ = false, boot_volume_ = false;
	kaos_handle_t started_ = 0;

	Caller me_;
	kaos_handle_t set_ = 0, devices_signal_ = 0, devices_bell_ = 0;
	TreeVolume root_{"root", 0}, dev_{"dev", 0};
	BootVolume boot_;
	Own own_[kOwn];
	std::vector<Mount> mounts_;
	uint32_t next_mount_ = 1;
	std::unordered_map<uint64_t, Client> clients_;
	uint64_t next_client_ = 1;
	devices::Client manager_;
	log::Writer log_;

	// The workers and what goes between them and the answering thread.
	service::Lock lock_;
	std::deque<Job> jobs_;
	std::deque<Result> results_;
	kaos_handle_t wake_[kWorkers]{}, posted_ = 0;
	bool idle_[kWorkers]{};
	uint32_t workers_ = 0;

	launch::Launcher launcher_;
	bool can_launch_ = false;
	kaos_handle_t loader_ = 0, sched_ = 0;
	std::unordered_map<uint32_t, std::string> disks_; // the block devices that were looked at
	std::vector<uint32_t> disk_order_;     // by their names, which the tree gives (LLD-05.1 §4.8)
	std::unordered_set<uint32_t> looking_; // whose table is being read
	std::vector<Away> away_;
	std::vector<Part> parts_;
	uint64_t memory_ = 0;                          // of the machine, in pages
	std::vector<std::unique_ptr<Remote>> remotes_; // volume kOwn is the first
	kaos_handle_t stop_ = 0, stopped_ = 0;
	bool stopping_ = false;
	uint64_t stop_by_ = 0;
};

} // namespace kaos::vfs
