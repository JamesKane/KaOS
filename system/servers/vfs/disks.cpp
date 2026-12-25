// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Disks, partitions and the volumes on them (LLD-06.2 §4.11 to §4.14): a disk is looked at, each
// partition is shown to the file systems, and what one of them takes is mounted under its name
// in `/`. A volume's server is a team of its own, which the vfs starts, watches and starts
// again. None of this is done by the thread that answers: it only hands out the work and takes
// what comes back.
#include "vfs.hpp"

#include <algorithm>
#include <array>
#include <kaos/abi/rights.h>
#include <kaos/deviceclient/disk.hpp>
#include <kaos/loader/client.hpp>
#include <kaos/partition/partition.hpp>
#include <kaos/service/protocol.h>
#include <kaos/service/service.hpp>
#include <string>

namespace kaos::vfs {

using service::Ask;
using service::Hold;
using service::kcall;
using service::self;

namespace {

// The file systems, in the order in which they are asked. A partition's type would put its
// own first; there is one so far.
struct Kind {
	const char* name;
	const char* image;
};
Kind kServers[] = {{"kfs", "system/servers/kfs"}};
constexpr uint32_t kKinds = sizeof kServers / sizeof kServers[0];

constexpr int64_t kKilled = -9;

uint64_t now()
{
	return service::now(*self().support);
}

void kill(kaos_handle_t domain)
{
	if (domain != 0) {
		(void)kcall(KAOS_SYS_DOMAIN_KILL, domain, uint64_t(kKilled));
	}
}

// Blocks of a disk, one request at a time: a table is a few of them.
class DiskReader final : public partition::Reader
{
  public:
	DiskReader(devices::Disk& disk, uint32_t block) : disk_(disk), block_(block) {}
	bool read(uint64_t first, uint32_t blocks, std::span<uint8_t> to) override
	{
		const auto room = uint32_t(disk_.pool().size() / block_);
		if (room == 0 || to.size() != size_t{blocks} * block_) {
			return false;
		}
		for (size_t done = 0; blocks != 0;) {
			const uint32_t n = std::min(blocks, room);
			if (!disk_.submit({.tag = ++tag_,
			                   .op = KAOS_BLOCK_READ,
			                   .flags = 0,
			                   .blocks = n,
			                   .first = first,
			                   .offset = 0,
			                   .reserved = {}})) {
				return false;
			}
			disk_.ring();
			kaos_block_completion c{};
			while (!disk_.next(c)) {
				if (disk_.wait(now() + kCallTime) != KAOS_DEV_DONE) {
					return false;
				}
			}
			if (c.status != KAOS_DEV_DONE) {
				return false;
			}
			std::copy_n(reinterpret_cast<const uint8_t*>(disk_.pool().data()), size_t{n} * block_,
			            to.data() + done);
			done += size_t{n} * block_;
			first += n;
			blocks -= n;
		}
		return true;
	}

  private:
	devices::Disk& disk_;
	uint32_t block_;
	uint64_t tag_ = 0;
};

// What PROBED and SERVING say. 0: status; 1: flags; 2, 3: the UUID; 4: the name's length; the
// name.
bool label_of(const Ask& ask, Label& out)
{
	const uint32_t words = ask.count - ask.caps;
	if (words < 5 || ask.words[0] != 0) {
		return false;
	}
	const uint64_t size = ask.words[4];
	if (size > KAOS_FS_NAME_MAX || size > (uint64_t{words} - 5) * 8) {
		return false;
	}
	out.flags = uint32_t(ask.words[1]);
	std::copy_n(reinterpret_cast<const uint8_t*>(&ask.words[2]), 16, out.uuid);
	out.name.assign(reinterpret_cast<const char*>(&ask.words[5]), size);
	return true;
}

// A badge of its own for one user of a partition. The driver keeps one session for each badge
// and ends it when the badge is gone, so a prober and each start of a server get their own.
// `of` is given up.
kaos_handle_t own_range(const Caller& me, kaos_handle_t of, uint64_t count, uint32_t access)
{
	const devices::Disk whole(of);
	kaos_handle_t out = 0;
	return of != 0 && whole.range(me, 0, count, access, out) == KAOS_DEV_DONE ? out : 0;
}

struct WorkerStart {
	Vfs* vfs;
	uint32_t index;
};

} // namespace

Remote* Vfs::remote(uint64_t volume)
{
	return volume >= kOwn && volume - kOwn < remotes_.size() ? remotes_[volume - kOwn].get()
	                                                         : nullptr;
}

// ---- The workers ----

bool Vfs::open_launcher()
{
	// `kfs=<path>`: the image of KFS's server, if it is not at its usual place. A test has
	// another one there (LLD-12.2 §4.2: a variant of a program has a path of its own).
	const auto& startup = self().startup;
	for (uint32_t i = 1; i < startup.header().argc; i++) {
		const char* const a = startup.argument(i);
		if (std::strncmp(a, "kfs=", 4) == 0) {
			kServers[0].image = a + 4; // the startup block outlives everything
		}
	}
	loader_ = self().startup.slot(KAOS_SLOT_LOADER);
	posted_ = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	stop_ = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	stopped_ = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	sched_ = kcall(KAOS_SYS_SCHED_CREATE, KAOS_SCHED_TIMESHARE, 37).r1; // until it sets its own
	if (posted_ == 0 || stop_ == 0 || stopped_ == 0 ||
	    kcall(KAOS_SYS_WAITSET_WATCH, set_, posted_, 1, kPostedCookie).status != KAOS_OK ||
	    kcall(KAOS_SYS_WAITSET_WATCH, set_, stop_, 1, kStopCookie).status != KAOS_OK) {
		return false;
	}
	if (loader_ == 0 || sched_ == 0) {
		return true; // no volume of a disk can be mounted; the rest works
	}
	loader::Image runtime_loader; // it stays loaded as long as the launcher is used
	loader::ErrorDetail detail;
	if (loader::load_boot(loader_, me_, "system/runtime_loader", 0, runtime_loader, detail) != 0) {
		return true;
	}
	launcher_.open(self().support, self().startup.slot(KAOS_SLOT_DOMAIN), runtime_loader,
	               self().startup.header().random);
	for (uint32_t i = 0; i < kWorkers; i++) {
		wake_[i] = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
		auto* const w = new WorkerStart{this, i}; // for good, as the thread is
		if (wake_[i] == 0 ||
		    !service::spawn(work, reinterpret_cast<uint64_t>(w), 90, "vfs.worker")) {
			delete w;
			break;
		}
		workers_++;
	}
	can_launch_ = workers_ != 0;
	return true;
}

void Vfs::work(uint64_t start)
{
	const WorkerStart w = *reinterpret_cast<const WorkerStart*>(start);
	Vfs& v = *w.vfs;
	const Caller me = service::me();
	for (;;) {
		Job job;
		{
			const Hold hold(v.lock_);
			if (v.jobs_.empty()) {
				v.idle_[w.index] = true;
			} else {
				job = std::move(v.jobs_.front());
				v.jobs_.pop_front();
			}
		}
		if (job) {
			job(me);
		} else {
			(void)kcall(KAOS_SYS_SIGNAL_WAIT, v.wake_[w.index], 1);
		}
	}
}

void Vfs::post(Job job)
{
	kaos_handle_t wake = 0;
	{
		const Hold hold(lock_);
		jobs_.push_back(std::move(job));
		for (uint32_t i = 0; i < workers_ && wake == 0; i++) {
			if (idle_[i]) {
				idle_[i] = false;
				wake = wake_[i];
			}
		}
	}
	if (wake != 0) { // else one that is busy takes it next
		(void)kcall(KAOS_SYS_SIGNAL_RAISE, wake, 1);
	}
}

void Vfs::result(Result r)
{
	{
		const Hold hold(lock_);
		results_.push_back(std::move(r));
	}
	(void)kcall(KAOS_SYS_SIGNAL_RAISE, posted_, 1);
}

void Vfs::take_results()
{
	(void)kcall(KAOS_SYS_SIGNAL_WAIT, posted_, 1, 1 /* no wait */);
	for (;;) {
		Result r;
		{
			const Hold hold(lock_);
			if (results_.empty()) {
				return;
			}
			r = std::move(results_.front());
			results_.pop_front();
		}
		r();
	}
}

// A new team from the boot image, with these grants and one argument. 0: it runs. ~0: there
// is no such image.
uint64_t Vfs::launch(const Caller& me, const char* image, const char* argument,
                     const launch::Grant* grants, uint32_t count, launch::Team& team)
{
	const std::string path = std::string("/") + image;
	const std::string name = path.substr(path.rfind('/') + 1);
	const std::string signature = "application/x-vnd.kaos-" + name;
	const char* const argv[] = {path.c_str(), argument};
	launch::Request r;
	r.boot_name = image;
	r.path = path.c_str();
	r.name = name.c_str();
	r.signature = signature.c_str();
	r.argv = argv;
	r.argc = 2;
	r.flags = KAOS_STARTUP_BOOT;
	r.loader.badge = loader_;
	r.syslog.badge = self().startup.slot(KAOS_SLOT_SYSLOG);
	r.sched = sched_;
	r.grants = grants;
	r.grant_count = count;
	launch::Prepared exe;
	loader::ErrorDetail why;
	if (launch::Launcher::prepare(r, me, exe, why) != 0) {
		return ~uint64_t{0};
	}
	const uint64_t status = launcher_.start(r, me, exe, team);
	return status == ~uint64_t{0} ? 1 : status;
}

// ---- Looking at a disk ----

void Vfs::look(uint32_t device, std::string name)
{
	looking_.insert(device);
	post([this, device, name = std::move(name)](const Caller& me) {
		const auto found = std::make_shared<std::vector<Part>>();
		const auto table = std::make_unique<partition::Table>();
		kaos_handle_t driver = 0;
		bool damaged = false, read = false;
		// A node is in the list a moment before its driver counts as one that runs.
		uint32_t tag = KAOS_DEV_NOT_READY;
		for (const uint64_t until = now() + kCallTime;;) {
			tag = manager_.open(me, device, KAOS_ACCESS_ALL, driver);
			if (tag != KAOS_DEV_NOT_READY || now() >= until) {
				break;
			}
			service::sleep_until(now() + 10'000'000);
		}
		if (tag == KAOS_DEV_DONE) {
			devices::Disk disk(driver);
			kaos_block_info info{};
			if (disk.info(me, info) == KAOS_DEV_DONE && disk.open(me) == KAOS_DEV_DONE) {
				DiskReader reader(disk, info.block_size);
				if (partition::look(reader, info.block_size, info.blocks, *table)) {
					read = true;
					damaged = table->damaged;
					for (uint32_t i = 0; i < table->count && !damaged; i++) {
						const partition::Entry& e = table->entries[i];
						Part p;
						p.device = device;
						p.number = e.number;
						p.first = e.first;
						p.count = e.count;
						std::copy_n(e.type, 16, p.type);
						std::copy_n(e.unique, 16, p.unique);
						p.table_name.assign(e.name, e.name_size);
						// The vfs's own, with CONTROL: only so can a range be made of it.
						if (disk.range(me, e.first, e.count, KAOS_ACCESS_ALL, p.range) ==
						    KAOS_DEV_DONE) {
							found->push_back(std::move(p));
						}
					}
				}
			}
		}
		result([this, device, found, damaged, read, name] {
			looking_.erase(device);
			const auto a = std::ranges::find(away_, name, &Away::name);
			if (a != away_.end()) {
				if (!read) { // its driver has ended again, or the disk cannot be read
					return;
				}
				const Away was = std::move(*a);
				away_.erase(a);
				if (disk_back(was, device, *found)) {
					return;
				}
				say(3, "/dev/" + name + ": another disk is there now");
				disk_gone(was.device);
			}
			if (damaged) {
				say(3, "/dev/" + name + ": its partition table is damaged: nothing is mounted");
			}
			for (Part& p : *found) {
				parts_.push_back(std::move(p));
				probe(uint32_t(parts_.size() - 1), 0);
			}
		});
	});
}

// The next file system is asked whether the partition is its own.
void Vfs::probe(uint32_t part, uint32_t server)
{
	Part& p = parts_[part];
	if (server >= kKinds || stopping_ || p.state == KAOS_VFS_PART_GONE) {
		p.state = p.state == KAOS_VFS_PART_GONE ? p.state : uint32_t{KAOS_VFS_PART_UNKNOWN};
		return;
	}
	p.answered = false;
	const uint32_t number = ++p.probes;
	const kaos_handle_t range = copy_of(p.range);
	const kaos_handle_t badge =
	    kcall(KAOS_SYS_BADGE_MINT, self().endpoint, kReportBadge | kReportProber << 56 | part).r1;
	post([this, part, server, number, range, badge, count = p.count](const Caller& me) {
		kaos_handle_t block = own_range(me, range, count, KAOS_ACCESS_READ), vfs = badge;
		kaos_handle_t control = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
		kaos_handle_t set = kcall(KAOS_SYS_WAITSET_CREATE).r1;
		const launch::Grant grants[] = {
		    {"block", block, KAOS_RIGHT_CALL, KAOS_KIND_BADGE},
		    {"vfs", vfs, KAOS_RIGHT_CALL, KAOS_KIND_BADGE},
		    {"control", control, KAOS_RIGHT_WAIT, KAOS_KIND_SIGNAL},
		};
		launch::Team team;
		const uint64_t status = block != 0 && vfs != 0 && control != 0 && set != 0
		                            ? launch(me, kServers[server].image, "--probe", grants, 3, team)
		                            : 1;
		if (status == 0) {
			// It reports and ends. One that does neither in time is ended.
			kaos_wait_event e{};
			(void)kcall(KAOS_SYS_WAITSET_WATCH, set, team.domain, KAOS_WS_ENDED, 1);
			(void)kcall(KAOS_SYS_WAITSET_WAIT, set, reinterpret_cast<uint64_t>(&e), 1,
			            now() + kProberTime);
			kill(team.domain);
			launch::Launcher::close(team);
		}
		service::close(block);
		service::close(vfs);
		service::close(control);
		service::close(set);
		result([this, part, server, number] {
			if (parts_[part].probes == number) {
				probed(part, server);
			}
		});
	});
}

void Vfs::probed(uint32_t part, uint32_t server)
{
	Part& p = parts_[part];
	if (p.state == KAOS_VFS_PART_GONE) {
		return;
	}
	if (!p.answered) {
		return probe(part, server + 1);
	}
	p.server = server;
	p.state = KAOS_VFS_PART_KNOWN;
	(void)mount_part(part); // a fixed disk's volumes are mounted at once
}

// ---- A volume and its server ----

bool Vfs::mount_part(uint32_t part)
{
	Part& p = parts_[part];
	if (stopping_ || !can_launch_ ||
	    (p.state != KAOS_VFS_PART_KNOWN && p.state != KAOS_VFS_PART_GIVEN_UP)) {
		return false;
	}
	auto r = std::make_unique<Remote>();
	r->id = kOwn + uint32_t(remotes_.size()); // a number is never used again
	r->part = part;
	r->label = p.label;
	r->endpoint = kcall(KAOS_SYS_ENDPOINT_CREATE, 1024).r1;
	r->master = kcall(KAOS_SYS_BADGE_MINT, r->endpoint, KAOS_FS_BADGE_MASTER).r1;
	r->memory =
	    kcall(KAOS_SYS_MEM_CREATE, (fsserver::kStateBytes + 4095) / 4096, KAOS_MEM_EAGER).r1;
	if (r->endpoint == 0 || r->master == 0 || r->memory == 0) {
		service::close(r->endpoint);
		service::close(r->master);
		service::close(r->memory);
		return false;
	}
	p.state = KAOS_VFS_PART_MOUNTED;
	p.volume = r->id;
	remotes_.push_back(std::move(r));
	start_server(*remotes_.back());
	return true;
}

void Vfs::start_server(Remote& r)
{
	if (away(parts_[r.part].device)) { // no end of the server's: it is not counted
		r.state = Remote::State::Waiting;
		r.start_at = now() + kSecond / 4;
		return;
	}
	r.state = Remote::State::Starting;
	r.start_number++;
	r.start_by = now() + kStartTime;
	r.start_at = r.probe_at = 0;
	r.misses = 0;
	r.asked = false;
	service::close(r.control);
	r.control = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	const uint32_t id = r.id, number = r.start_number, server = parts_[r.part].server;
	const kaos_handle_t endpoint = copy_of(r.endpoint), range = copy_of(parts_[r.part].range),
	                    memory = copy_of(r.memory), control = copy_of(r.control);
	const kaos_handle_t badge =
	    kcall(KAOS_SYS_BADGE_MINT, self().endpoint,
		      kReportBadge | kReportServer << 56 | uint64_t{number} << 32 | id)
	        .r1;
	const uint64_t count = parts_[r.part].count;
	post([=, this](const Caller& me) {
		// Without CONTROL: a file system has no say over the disk's cache.
		kaos_handle_t h[] = {
		    endpoint, own_range(me, range, count, uint32_t{KAOS_ACCESS_READ} | KAOS_ACCESS_WRITE),
		    memory, control, badge};
		const launch::Grant grants[] = {
		    {"service", h[0], uint32_t{KAOS_RIGHT_REPLY} | KAOS_RIGHT_MANAGE | KAOS_RIGHT_GRANT,
			 KAOS_KIND_ENDPOINT},
		    {"block", h[1], KAOS_RIGHT_CALL, KAOS_KIND_BADGE},
		    {"state", h[2],
			 uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_MAP_WRITE | KAOS_RIGHT_INSPECT,
			 KAOS_KIND_MEMORY},
		    {"control", h[3], KAOS_RIGHT_WAIT, KAOS_KIND_SIGNAL},
		    {"vfs", h[4], KAOS_RIGHT_CALL, KAOS_KIND_BADGE},
		};
		const std::string argument = "volume=" + std::to_string(id);
		launch::Team team;
		bool all = true;
		for (const kaos_handle_t each : h) {
			all = all && each != 0;
		}
		const uint64_t status =
		    all ? launch(me, kServers[server].image, argument.c_str(), grants, 5, team) : 1;
		for (kaos_handle_t& each : h) {
			service::close(each);
		}
		result([this, id, number, status, team] {
			Remote* const r = remote(id);
			launch::Team t = team;
			if (r == nullptr || r->start_number != number || r->state != Remote::State::Starting) {
				if (status == 0) { // it was given up meanwhile
					kill(t.domain);
					launch::Launcher::close(t);
				}
				return;
			}
			if (status != 0) {
				say(3, "volume " + std::to_string(id) + ": its server does not start");
				return failed(*r);
			}
			r->team = t;
			(void)kcall(KAOS_SYS_WAITSET_WATCH, set_, t.domain, KAOS_WS_ENDED, kServerCookie + id);
		});
	});
}

// The server says that it has mounted the volume: after its first start, and after each other.
void Vfs::serving(Remote& r, const Label& label)
{
	r.state = Remote::State::Serving;
	r.start_by = 0;
	r.probe_at = now() + kProbeTime;
	if (r.mount != 0) {
		return say(5, "volume " + std::to_string(r.id) + ": its server is back");
	}
	r.label = label;
	// Its name in `/`, which nothing else there has.
	std::string name = label.name.substr(0, 200);
	for (char& c : name) {
		c = c == '/' || uint8_t(c) < 0x20 ? '_' : c;
	}
	if (name.empty() || name == "." || name == "..") {
		name = "disk";
	}
	const std::string base = name;
	for (uint32_t n = 1; root_.find(name) != 0; n++) {
		name = base + " " + std::to_string(n);
	}
	if (!mount(name, r.id, 0, kAll)) {
		return drop(r, KAOS_VFS_PART_GIVEN_UP, "there is no memory to mount it");
	}
	r.mount = mounts_.back().id;
	r.name = name;
	say(5, "volume " + std::to_string(r.id) + " is mounted at /" + name);
}

// The server's domain has ended.
void Vfs::ended(uint32_t volume)
{
	Remote* const r = remote(volume);
	kaos_domain_info i{};
	if (r == nullptr || r->team.domain == 0 ||
	    kcall(KAOS_SYS_DOMAIN_INFO, r->team.domain, reinterpret_cast<uint64_t>(&i)).status !=
	        KAOS_OK ||
	    i.state != KAOS_DOMAIN_DEAD) {
		return;
	}
	(void)kcall(KAOS_SYS_WAITSET_WATCH, set_, r->team.domain, 0, 0);
	launch::Launcher::close(r->team);
	r->team = {};
	if (r->state == Remote::State::Stopping) {
		return; // the one who stops it goes on
	}
	say(3, "volume " + std::to_string(volume) + ": its server ended, " +
	           std::to_string(int64_t{i.exit_code}));
	failed(*r);
}

// An end that nobody asked for: again after 0, 1 and 4 s, and not a third time in a minute.
void Vfs::failed(Remote& r)
{
	const uint64_t t = now();
	std::copy_backward(r.ended, r.ended + kEndsMax - 1, r.ended + kEndsMax);
	r.ended[0] = t;
	uint32_t recent = 0;
	for (const uint64_t when : r.ended) {
		recent += when != 0 && t - when < kEndsWindow ? 1 : 0;
	}
	if (recent >= kEndsMax) {
		return drop(r, KAOS_VFS_PART_GIVEN_UP, "its server ended three times in a minute");
	}
	r.state = Remote::State::Waiting;
	r.start_at = t + (recent <= 1 ? 0 : recent == 2 ? kSecond : 4 * kSecond);
}

// The volume is no more: its server, its mount, its endpoint. Calls to it fail from now on.
void Vfs::drop(Remote& r, uint32_t part_state, const char* why)
{
	if (r.state == Remote::State::Gone) {
		return;
	}
	if (why != nullptr) {
		say(3, "volume " + std::to_string(r.id) + " is given up: " + why);
	}
	if (r.team.domain != 0) {
		(void)kcall(KAOS_SYS_WAITSET_WATCH, set_, r.team.domain, 0, 0);
		kill(r.team.domain);
		launch::Launcher::close(r.team);
		r.team = {};
	}
	unmount(r.id, why != nullptr);
	if (r.id == root_volume_) {
		root_lost();
	}
	for (auto& [badge, c] : clients_) {
		if (const auto it = c.others.find(r.id); it != c.others.end()) {
			service::close(it->second);
			c.others.erase(it);
		}
	}
	service::close(r.master);
	service::close(r.endpoint);
	service::close(r.memory);
	service::close(r.control);
	r.state = Remote::State::Gone;
	r.mount = 0;
	Part& p = parts_[r.part];
	p.state = p.state == KAOS_VFS_PART_GONE ? p.state : part_state;
	p.volume = 0;
	if (r.stop_token != 0) {
		reply(r.stop_token, KAOS_FS_DONE);
		r.stop_token = 0;
	}
}

// STOP to the server, for UNMOUNT and for the system's end.
void Vfs::stop_server(Remote& r, bool even_if, uint64_t token)
{
	r.state = Remote::State::Stopping;
	r.stop_token = token;
	const uint32_t id = r.id, number = r.start_number;
	const kaos_handle_t master = copy_of(r.master);
	post([this, id, number, even_if, master](const Caller& me) {
		kaos_handle_t to = master;
		me.words[0] = even_if ? uint64_t{KAOS_FS_STOP_EVEN_IF} : 0;
		me.words[1] = 0; // a fid of any session keeps it
		const kaos_sysret s = kaos_syscall_short(KAOS_SYS_IPC_CALL, to, KAOS_FS_STOP,
		                                         kaos_meta(2, 0), now() + kServerStop, 0);
		service::close(to);
		const uint64_t tag = s.status == KAOS_OK ? s.r1 : uint64_t{KAOS_FS_NOT_READY};
		std::array<uint64_t, 3> users{}; // of a volume that is BUSY
		if (tag == KAOS_FS_BUSY && kaos_meta_words(s.r2) == users.size()) {
			std::copy_n(&me.words[0], users.size(), users.begin());
		}
		result([this, id, number, even_if, tag, users] {
			Remote* const r = remote(id);
			if (r == nullptr || r->start_number != number || r->state != Remote::State::Stopping) {
				return;
			}
			if (tag != KAOS_FS_DONE && even_if) {
				say(3, "volume " + std::to_string(id) + ": its server did not stop in order, " +
				           std::to_string(tag) + ": what was not synced may be lost");
			}
			if (tag == KAOS_FS_DONE || even_if) {
				return drop(*r, KAOS_VFS_PART_KNOWN, nullptr);
			}
			const uint64_t token = r->stop_token;
			r->stop_token = 0;
			if (r->team.domain == 0) { // it ended meanwhile
				reply(token, tag);
				return failed(*r);
			}
			r->state = Remote::State::Serving;
			r->probe_at = now() + kProbeTime;
			std::copy(users.begin(), users.end(), &me_.words[0]);
			reply(token, tag, users.size());
		});
	});
}

void Vfs::timers(uint64_t t)
{
	for (const auto& each : remotes_) {
		Remote& r = *each;
		switch (r.state) {
		case Remote::State::Waiting:
			if (t >= r.start_at) {
				start_server(r);
			}
			break;
		case Remote::State::Starting:
			if (r.start_by != 0 && t >= r.start_by) {
				r.start_by = 0;
				say(3, "volume " + std::to_string(r.id) + ": its server did not mount it in time");
				kill(r.team.domain); // its end follows
			}
			break;
#if !defined(KAOS_VFS_FLAW_NO_PROBE)
		case Remote::State::Serving:
			if (away(parts_[r.part].device)) { // it may be waiting for its disk
				r.probe_at = t + kProbeTime;
			} else if (!r.asked && t >= r.probe_at) {
				ask(r);
			}
			break;
#endif
		default:
			break;
		}
	}
	for (size_t i = 0; i < away_.size();) {
		if (t < away_[i].until) {
			i++;
			continue;
		}
		const uint32_t device = away_[i].device;
		away_.erase(away_.begin() + ptrdiff_t(i));
		disk_gone(device);
	}
	root_timers(t);
	if (stopping_ && stop_by_ != 0) {
		bool all = true;
		for (const auto& each : remotes_) {
			all = all && each->state == Remote::State::Gone;
		}
		if (all || t >= stop_by_) {
			for (const auto& each : remotes_) {
				drop(*each, KAOS_VFS_PART_KNOWN, nullptr); // as after a power cut, if it must be
			}
			stop_by_ = 0;
			(void)kcall(KAOS_SYS_SIGNAL_RAISE, stopped_, 1);
		}
	}
}

// The earliest of what timers() waits for. 0: nothing.
uint64_t Vfs::next_timer() const
{
	uint64_t next = stop_by_;
	const auto sooner = [&](uint64_t when) {
		next = when != 0 && (next == 0 || when < next) ? when : next;
	};
	for (const Away& a : away_) {
		sooner(a.until);
	}
	sooner(root_by_);
	sooner(root_say_at_);
	sooner(root_settling_ ? root_settled_ : 0);
	for (const auto& each : remotes_) {
		const Remote& r = *each;
		sooner(r.state == Remote::State::Waiting ? std::max<uint64_t>(r.start_at, 1) : 0);
		sooner(r.state == Remote::State::Starting ? r.start_by : 0);
#if !defined(KAOS_VFS_FLAW_NO_PROBE)
		sooner(r.state == Remote::State::Serving && !r.asked ? r.probe_at : 0);
#endif
	}
	return next;
}

// PROBE, which a server's endpoint thread answers at once whatever its disk does (§4.13).
// LLD-06.8 §2: the servers' caches together may have a part of the machine's memory. Each hears
// of its share when it begins to serve, and with each PROBE. 0: the machine did not say.
uint64_t Vfs::share() const
{
	uint64_t servers = 0;
	for (const auto& each : remotes_) {
		servers += each->state != Remote::State::Gone ? 1 : 0;
	}
	return memory_ / kCachePart / std::max<uint64_t>(servers, 1);
}

void Vfs::ask(Remote& r)
{
	r.asked = true;
	const uint32_t id = r.id, number = r.start_number;
	const kaos_handle_t master = copy_of(r.master);
	const uint64_t pages = share();
	post([this, id, number, master, pages](const Caller& me) {
		kaos_handle_t to = master;
		me.words[0] = pages;
		const kaos_sysret s = kaos_syscall_short(KAOS_SYS_IPC_CALL, to, KAOS_FS_PROBE,
		                                         kaos_meta(1, 0), now() + kProbeTime, 0);
		service::close(to);
		const bool answered = s.status == KAOS_OK;
		result([this, id, number, answered] {
			Remote* const r = remote(id);
			if (r == nullptr || r->start_number != number || r->state != Remote::State::Serving) {
				return;
			}
			r->asked = false;
			const bool waits = away(parts_[r->part].device);
			r->misses = answered || waits ? 0 : r->misses + 1;
			r->probe_at = now() + (answered ? kProbeTime : 0);
			if (r->misses >= kProbeMisses) {
				say(3, "volume " + std::to_string(id) + ": its server does not answer");
				r->state = Remote::State::Starting; // until its end is seen
				r->start_by = 0;
				kill(r->team.domain);
			}
		});
	});
}

// ---- Calls ----

// PROBED from a prober and SERVING from a server, each on the badge that it was started with.
void Vfs::report(Ask& ask)
{
	const uint64_t whose = ask.badge >> 56 & 0x1F;
	const auto index = uint32_t(ask.badge);
	const auto number = uint32_t(ask.badge >> 32 & 0xFFFFFF);
	Label label;
	if (ask.tag == KAOS_VFS_RANGE && whose == kReportServer) {
		return range_again(ask, index, number);
	}
	const bool good = label_of(ask, label);
	if (ask.tag == KAOS_VFS_PROBED && whose == kReportProber && index < parts_.size()) {
		Part& p = parts_[index];
		if (good) {
			p.answered = true;
			p.label = std::move(label);
		}
		return ask.answer(KAOS_FS_DONE);
	}
	Remote* const r = whose == kReportServer ? remote(index) : nullptr;
	if (ask.tag == KAOS_VFS_SERVING && r != nullptr && r->start_number == number &&
	    r->state == Remote::State::Starting && good) {
		serving(*r, label);
		ask.words[0] = share(); // of the memory, for its cache
		return ask.answer(r->state == Remote::State::Serving ? KAOS_FS_DONE : KAOS_FS_NO_MEMORY, 1);
	}
	ask.answer(KAOS_FS_NOT_ALLOWED);
}

// CONNECT for a volume of a disk: its server makes the session, and a worker asks it.
void Vfs::connect_other(Ask& ask, Client& c, uint32_t volume)
{
	Remote* const r = remote(volume);
	if (r == nullptr || r->state == Remote::State::Gone) {
		return ask.answer(KAOS_FS_NOT_FOUND);
	}
	if (const auto it = c.others.find(volume); it != c.others.end()) {
		const kaos_handle_t copy = copy_of(it->second);
		return copy != 0 ? ask.give(KAOS_FS_DONE, copy, 0) : ask.answer(KAOS_FS_NO_MEMORY);
	}
	if (r->mount == 0) {
		return ask.answer(KAOS_FS_NOT_READY);
	}
	const uint64_t token = ask.take_token(), key = ask.badge, koid = c.koid;
	const uint64_t flags = ((c.flags & KAOS_VFS_SYSTEM) != 0 ? fsserver::kSessionSystem : 0U) |
	                       ((c.flags & KAOS_VFS_BY_ID) != 0 ? fsserver::kSessionById : 0U);
	const kaos_handle_t master = copy_of(r->master);
	post([this, token, key, koid, flags, volume, master](const Caller& me) {
		kaos_handle_t to = master;
		me.words[0] = flags;
		me.words[1] = koid;
		const kaos_sysret s = kaos_syscall_short(KAOS_SYS_IPC_CALL, to, KAOS_FS_SESSION,
		                                         kaos_meta(2, 0), now() + kCallTime, 0);
		service::close(to);
		const kaos_handle_t badge =
		    s.status == KAOS_OK && s.r1 == KAOS_FS_DONE && kaos_meta_recv_caps(s.r2) == 1
		        ? me.words[kaos_meta_words(s.r2) - 1]
		        : 0;
		result([this, token, key, volume, badge] {
			kaos_handle_t made = badge;
			const auto it = clients_.find(key);
			const Remote* const r = remote(volume);
			if (made == 0 || it == clients_.end() || r == nullptr ||
			    r->state == Remote::State::Gone) {
				service::close(made);
				return reply(token, KAOS_FS_NOT_READY);
			}
			kaos_handle_t& mine = it->second.others[volume];
			if (mine != 0) {
				service::close(made); // another call of this client was faster
			} else {
				mine = made;
			}
			reply(token, KAOS_FS_DONE, 0, copy_of(mine));
		});
	});
}

// CROSS into a volume of a disk, after the proof was good: an export of its root, which is
// the floor of what comes from it.
void Vfs::cross_other(Ask& ask, const Mount& m)
{
	Remote* const r = remote(m.volume);
	if (r == nullptr || r->state == Remote::State::Gone) {
		return ask.answer(KAOS_FS_NOT_FOUND);
	}
	const uint64_t token = ask.take_token();
	const uint32_t volume = m.volume, rights = m.rights;
	const Ino directory = m.directory; // 0: the root; else the floor is this directory
	const kaos_handle_t master = copy_of(r->master);
	post([this, token, volume, rights, directory, master](const Caller& me) {
		kaos_handle_t to = master;
		me.words[0] = rights;
		me.words[1] = 0;
		me.words[2] = directory;
		const kaos_sysret s = kaos_syscall_short(KAOS_SYS_IPC_CALL, to, KAOS_FS_ROOT,
		                                         kaos_meta(3, 0), now() + kCallTime, 0);
		service::close(to);
		const kaos_handle_t there =
		    s.status == KAOS_OK && s.r1 == KAOS_FS_DONE && kaos_meta_recv_caps(s.r2) == 1
		        ? me.words[kaos_meta_words(s.r2) - 1]
		        : 0;
		result([this, token, volume, directory, there] {
			if (there == 0) {
				return reply(token, KAOS_FS_NOT_READY);
			}
			me_.words[0] = volume;
			me_.words[1] = directory; // 0: the root; its number is the server's own matter
			reply(token, KAOS_FS_DONE, 2, there);
		});
	});
}

// MOUNT. 0: the disk's node id, and above it the partition's number.
void Vfs::mount_call(Ask& ask)
{
	const auto device = uint32_t(ask.words[0]), number = uint32_t(ask.words[0] >> 32);
	for (uint32_t i = 0; i < parts_.size(); i++) {
		const Part& p = parts_[i];
		if (p.device != device || p.number != number || p.state == KAOS_VFS_PART_GONE) {
			continue;
		}
		if (p.state == KAOS_VFS_PART_MOUNTED) {
			ask.words[0] = p.volume;
			return ask.answer(KAOS_FS_BUSY, 1);
		}
		if (!mount_part(i)) {
			return ask.answer(p.state == KAOS_VFS_PART_KNOWN ? KAOS_FS_NO_MEMORY
			                                                 : KAOS_FS_UNSUPPORTED);
		}
		ask.words[0] = parts_[i].volume;
		return ask.answer(KAOS_FS_DONE, 1);
	}
	ask.answer(KAOS_FS_NOT_FOUND);
}

// UNMOUNT. 0: volume; 1: bit 0 even if it is in use.
void Vfs::unmount_call(Ask& ask)
{
	Remote* const r = remote(ask.words[0]);
	const bool even_if = (ask.words[1] & 1) != 0;
	if (r == nullptr || r->state == Remote::State::Gone) {
		return ask.answer(ask.words[0] != 0 && ask.words[0] < kOwn ? KAOS_FS_NOT_ALLOWED
		                                                           : KAOS_FS_NOT_FOUND);
	}
	if (r->state == Remote::State::Stopping) {
		return ask.answer(KAOS_FS_BUSY);
	}
	if (r->state != Remote::State::Serving) { // its server is not there to be asked
		if (!even_if) {
			return ask.answer(KAOS_FS_NOT_READY);
		}
		drop(*r, KAOS_VFS_PART_KNOWN, nullptr);
		return ask.answer(KAOS_FS_DONE);
	}
	stop_server(*r, even_if, ask.take_token());
}

// DISKS. 0: next, 0 at the end; 1: the disk; 2: the partition's number, its state above it;
// 3: first; 4: count; 5, 6: type; 7, 8: unique; 9: volume; 10: the name's length; the name.
void Vfs::disks(Ask& ask)
{
	const uint64_t at = ask.words[0];
	if (at >= parts_.size()) {
		return ask.answer(KAOS_FS_NOT_FOUND);
	}
	const Part& p = parts_[at];
	const std::string& name = p.label.name.empty() ? p.table_name : p.label.name;
	const size_t size = std::min<size_t>(name.size(), KAOS_FS_NAME_MAX);
	ask.words[0] = at + 1 < parts_.size() ? at + 1 : 0;
	ask.words[1] = p.device;
	ask.words[2] = p.number | uint64_t{p.state} << 32;
	ask.words[3] = p.first;
	ask.words[4] = p.count;
	std::copy_n(p.type, 16, reinterpret_cast<uint8_t*>(&ask.words[5]));
	std::copy_n(p.unique, 16, reinterpret_cast<uint8_t*>(&ask.words[7]));
	ask.words[9] = p.volume;
	ask.words[10] = size;
	ask.words[11 + size / 8] = 0;
	std::copy_n(name.data(), size, reinterpret_cast<char*>(&ask.words[11]));
	ask.answer(KAOS_FS_DONE, 11 + uint32_t((size + 7) / 8));
}

// A disk is no longer in the device_manager's list: its volumes go with it.
bool Vfs::away(uint32_t device) const
{
	return std::ranges::find(away_, device, &Away::device) != away_.end();
}

// It has left the list. Its driver may have ended, or the disk was taken out: then the driver
// says so to the badge of a range.
void Vfs::disk_away(uint32_t device, std::string name)
{
	const auto part = std::ranges::find_if(
	    parts_, [&](const Part& p) { return p.device == device && p.state != KAOS_VFS_PART_GONE; });
	if (part == parts_.end() || stopping_) {
		return disk_gone(device);
	}
	away_.push_back({device, std::move(name), now() + kDiskAway});
	post([this, device, range = copy_of(part->range)](const Caller& me) {
		bool ended = false;
		{
			const devices::Disk disk(range);
			kaos_block_info info{};
			ended = range == 0 || disk.info(me, info) == KAOS_DEV_NOT_READY;
		}
		result([this, device, ended] {
			const auto a = std::ranges::find(away_, device, &Away::device);
			if (a == away_.end()) {
				return;
			}
			if (ended) {
				return say(4, "/dev/" + a->name + ": its driver has ended");
			}
			away_.erase(a);
			disk_gone(device);
		});
	});
}

// The disk of this name is there again. The same: as many partitions, each where it was.
bool Vfs::disk_back(const Away& a, uint32_t device, std::vector<Part>& found)
{
	std::vector<uint32_t> old;
	for (uint32_t i = 0; i < parts_.size(); i++) {
		if (parts_[i].device == a.device && parts_[i].state != KAOS_VFS_PART_GONE) {
			old.push_back(i);
		}
	}
	bool same = old.size() == found.size();
	for (size_t i = 0; same && i < old.size(); i++) {
		const Part &was = parts_[old[i]], &is = found[i];
		same = was.number == is.number && was.first == is.first && was.count == is.count &&
		       std::equal(was.type, was.type + 16, is.type) &&
		       std::equal(was.unique, was.unique + 16, is.unique);
	}
	if (!same) {
		return false;
	}
	for (size_t i = 0; i < old.size(); i++) {
		Part& p = parts_[old[i]];
		service::close(p.range);
		p.range = std::exchange(found[i].range, 0);
		p.device = device;
		if (p.state == KAOS_VFS_PART_NEW || p.state == KAOS_VFS_PART_UNKNOWN) {
			p.state = KAOS_VFS_PART_NEW; // a prober may have been cut off
			probe(old[i], 0);
		}
	}
	say(5, "/dev/" + a.name + ": its driver is back");
	return true;
}

// RANGE, from a server whose driver has ended: a badge for its blocks at the new one.
void Vfs::range_again(Ask& ask, uint64_t index, uint32_t number)
{
	Remote* const r = remote(index);
	if (r == nullptr || r->start_number != number || r->state == Remote::State::Gone) {
		return ask.answer(KAOS_FS_NOT_FOUND);
	}
	const Part& p = parts_[r->part];
	if (away(p.device)) {
		return ask.answer(KAOS_FS_NOT_READY);
	}
	const uint64_t token = ask.take_token();
	post([this, token, range = copy_of(p.range), count = p.count](const Caller& me) {
		// None: the vfs has not yet seen that the driver has ended.
		const kaos_handle_t badge =
		    own_range(me, range, count, uint32_t{KAOS_ACCESS_READ} | KAOS_ACCESS_WRITE);
		result([this, token, badge] {
			reply(token, badge != 0 ? KAOS_FS_DONE : KAOS_FS_NOT_READY, 0, badge);
		});
	});
}

void Vfs::disk_gone(uint32_t device)
{
	for (Part& p : parts_) {
		if (p.device != device || p.state == KAOS_VFS_PART_GONE) {
			continue;
		}
		p.state = KAOS_VFS_PART_GONE;
		if (Remote* const r = remote(p.volume); r != nullptr) {
			drop(*r, KAOS_VFS_PART_GONE, "its disk is gone");
		}
		service::close(p.range);
	}
}

// ---- The end (§4.14) ----

// `init` has set STOP: no new mounts, and every server is told, all at once.
void Vfs::stopping()
{
	(void)kcall(KAOS_SYS_SIGNAL_WAIT, stop_, 1, 1 /* no wait */);
	if (stopping_) {
		return;
	}
	stopping_ = true;
	stop_by_ = now() + kServerStop;
	for (const auto& each : remotes_) {
		Remote& r = *each;
		if (r.state == Remote::State::Serving) {
			stop_server(r, true, 0);
		} else if (r.state != Remote::State::Stopping) {
			drop(r, KAOS_VFS_PART_KNOWN, nullptr);
		}
	}
}

void Vfs::stop()
{
	if (stop_ == 0) {
		return;
	}
	(void)kcall(KAOS_SYS_SIGNAL_RAISE, stop_, 1);
	(void)kcall(KAOS_SYS_SIGNAL_WAIT, stopped_, 1, now() + kServerStop + kSecond);
}

} // namespace kaos::vfs
