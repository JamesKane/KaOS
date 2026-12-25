// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The launch library's scenarios (LLD-03.1 §8), and the teams that they launch.
#include "launches.hpp"

#include <initializer_list>
#include <kaos/abi/kinds.h>
#include <kaos/abi/rights.h>
#include <kaos/crash.h>

#if defined(KAOS_KCALL_HOOK)
constinit uint32_t g_calls = 0, g_fail_at = 0; // the call that fails, from 1; 0: none
bool kaos_kcall_fails(uint64_t number)
{
	switch (number) { // what ends or closes something cannot fail
	case KAOS_SYS_CAP_CLOSE:
	case KAOS_SYS_CAP_INFO:
	case KAOS_SYS_DOMAIN_KILL:
	case KAOS_SYS_VM_UNMAP:
	case KAOS_SYS_ADDR_WAKE:
		return false;
	default:
		return g_fail_at != 0 && ++g_calls == g_fail_at;
	}
}
#endif

namespace scenario {

using namespace kaos;

Launches::Launches()
{
	me_ = service::me();
	loader::ErrorDetail detail;
	loader::Image runtime_loader;
	const kaos_handle_t slot = self().startup.slot(KAOS_SLOT_LOADER);
	NEED(loader::load_boot(slot, me_, "system/runtime_loader", 0, runtime_loader, detail) == 0, 0);
	launcher_.open(self().support, self().startup.slot(KAOS_SLOT_DOMAIN), runtime_loader,
	               self().startup.header().random);
	control_ = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	sched_ = kcall(KAOS_SYS_SCHED_CREATE, KAOS_SCHED_TIMESHARE, 37).r1;
	NEED(control_ != 0 && sched_ != 0, 0);
	request.path = self().startup.exe_path();
	request.boot_name = request.path + 1;
	request.signature = "application/x-vnd.kaos-test-child";
	request.authorities = KAOS_AUTH_LOG;
	request.flags = KAOS_STARTUP_BOOT;
	request.loader.badge = slot;
	request.sched = sched_;
	grant("init", self().init, uint32_t{KAOS_RIGHT_CALL} | KAOS_RIGHT_GRANT, KAOS_KIND_BADGE);
	grant("control", control_, KAOS_RIGHT_WAIT, KAOS_KIND_SIGNAL);
}

void Launches::grant(const char* name, kaos_handle_t h, uint32_t rights, uint8_t kind)
{
	grants_[request.grant_count++] = {name, h, rights, kind};
	request.grants = grants_;
}

uint64_t Launches::try_start(const char* argument, launch::Team& team)
{
	const char* const argv[] = {request.path, argument};
	request.argv = argv;
	request.argc = 2;
	launch::Prepared exe;
	loader::ErrorDetail detail;
	const uint32_t e = launch::Launcher::prepare(request, me_, exe, detail);
	NEED(e == 0, e);
	if (between != nullptr) {
		between(between_context);
	}
	const uint64_t status = launcher_.start(request, me_, exe, team);
	request.argv = nullptr;
	request.argc = 0;
	return status;
}
launch::Team Launches::start(const char* argument)
{
	launch::Team team;
	const uint64_t status = try_start(argument, team);
	NEED(status == KAOS_OK, status);
	return team;
}
int64_t Launches::wait_dead(const launch::Team& team)
{
	kaos_domain_info d{};
	while (kcall(KAOS_SYS_DOMAIN_INFO, team.domain, reinterpret_cast<uint64_t>(&d)).status ==
	           KAOS_OK &&
	       d.state != KAOS_DOMAIN_DEAD) {
		pause_ms(1);
	}
	return d.exit_code;
}
int64_t Launches::end_of(launch::Team& team)
{
	const int64_t code = wait_dead(team);
	launch::Failure why;
	NEED(!launcher_.read_failure(team, why), why.error);
	launch::Launcher::close(team);
	return code;
}
launch::Failure Launches::failure_of(launch::Team& team)
{
	const int64_t code = wait_dead(team);
	launch::Failure why;
	NEED(launcher_.read_failure(team, why), uint64_t(code));
	NEED(code == KAOS_EXIT_NOT_STARTED, uint64_t(code));
	launch::Launcher::close(team);
	return why;
}

namespace {

uint32_t rights_of(kaos_handle_t h, uint8_t& kind)
{
	kaos_cap_info i{};
	NEED(kcall(KAOS_SYS_CAP_INFO, h, reinterpret_cast<uint64_t>(&i)).status == KAOS_OK, h);
	kind = i.kind;
	return i.rights;
}

// ---- The children ------------------------------------------------------------------------------

// LLD-03.1 §3.3, right by right.
void child_slots()
{
	constexpr uint32_t kPass = uint32_t{KAOS_RIGHT_CALL} | KAOS_RIGHT_GRANT;
	constexpr struct {
		uint32_t slot;
		uint8_t kind;
		uint32_t rights;
	} kWant[] = {
	    {KAOS_SLOT_DOMAIN, KAOS_KIND_DOMAIN,
		 uint32_t{KAOS_RIGHT_MANAGE} | KAOS_RIGHT_INSPECT | KAOS_RIGHT_KILL},
	    {KAOS_SLOT_LOADER, KAOS_KIND_BADGE, KAOS_RIGHT_CALL},
	    {KAOS_SLOT_THREAD, KAOS_KIND_THREAD,
		 uint32_t{KAOS_RIGHT_MANAGE} | KAOS_RIGHT_INSPECT | KAOS_RIGHT_DEBUG | KAOS_RIGHT_DESTROY},
	    {KAOS_SLOT_SCHED, KAOS_KIND_SCHED_CONTEXT, uint32_t{KAOS_RIGHT_BIND} | KAOS_RIGHT_INSPECT},
	    {KAOS_SLOT_EXE_TEXT, KAOS_KIND_MEMORY, uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_MAP_EXEC},
	    {KAOS_SLOT_EXE_IMAGE, KAOS_KIND_MEMORY, KAOS_RIGHT_MAP_READ},
	    {16, KAOS_KIND_BADGE, kPass},            // init
	    {17, KAOS_KIND_SIGNAL, KAOS_RIGHT_WAIT}, // control
	    {18, KAOS_KIND_BADGE, KAOS_RIGHT_CALL},  // a grant
	    {19, KAOS_KIND_BADGE, kPass},            // the first mount's directory
	    {20, KAOS_KIND_BADGE, kPass},
	    {21, KAOS_KIND_SIGNAL, KAOS_RIGHT_RAISE}, // a descriptor's
	    {22, KAOS_KIND_BADGE, KAOS_RIGHT_CALL},
	    {23, KAOS_KIND_BADGE, KAOS_RIGHT_CALL}, // and another's
	};
	const kaos_startup_header& h = self().startup.header();
	NEED(h.slot_count == 24, h.slot_count);
	uint32_t next = 0;
	for (uint32_t i = 0; i < h.slot_count; i++) {
		const kaos_startup_slot& s = self().startup.slots()[i];
		if (s.handle == 0) {
			continue;
		}
		NEED(next < sizeof kWant / sizeof kWant[0] && kWant[next].slot == i, i);
#if defined(__KAOS__)
		if (i == KAOS_SLOT_EXE_TEXT ||
		    i == KAOS_SLOT_EXE_IMAGE) { // runtime_loader's: used and closed
			next++;
			continue;
		}
#endif
		uint8_t kind = 0;
		const uint32_t rights = rights_of(s.handle, kind);
		NEED(rights == kWant[next].rights, i << 16 | rights);
		NEED(kind == kWant[next].kind && kind == s.kind, i);
		next++;
	}
	NEED(next == sizeof kWant / sizeof kWant[0], next);

	// The mounts, the longest path first.
	NEED(h.mount_count == 2, h.mount_count);
	const kaos_startup_mount* const m = self().startup.mounts();
	NEED(kstd::StrView(self().startup.string(m[0].path)) == "/home/config", 0);
	NEED(m[0].slot == 20 && m[0].flags == KAOS_MOUNT_CREATE && m[0].rights == 5 && m[0].volume == 8,
	     m[0].slot);
	NEED(kstd::StrView(self().startup.string(m[1].path)) == "/home", 0);
	NEED(m[1].slot == 19 && m[1].flags == 0 && m[1].rights == 1 && m[1].volume == 7, m[1].slot);

	// The descriptors: 2 is 1's record, as `2>&1` makes it.
	NEED(h.fd_count == 3, h.fd_count);
	const kaos_startup_fd* const f = self().startup.fds();
	NEED(f[0].fd == 1 && f[1].fd == 2 && f[2].fd == 9, f[0].fd);
	NEED(f[0].slot == 21 && f[0].slots == 2 && f[0].kind == KAOS_FD_LOG, f[0].slot);
	NEED(f[1].slot == 21 && f[1].slots == 2 && f[1].record == f[0].record, f[1].slot);
	NEED(f[2].slot == 23 && f[2].slots == 1 && f[2].kind == KAOS_FD_NULL, f[2].slot);
	NEED(f[2].offset == 1234 && f[2].status_flags == 0x400 && f[2].record != f[0].record, 0);

	NEED(kstd::StrView(self().startup.environment("HOME")) == "/home", 0);
	NEED(kstd::StrView(self().startup.string(h.cwd_path)) == "/home/config", 0);
	NEED(h.umask == 027 && h.launch_flags == 3 && h.process_group == 77, h.umask);
	NEED(h.signal_mask == 0x11 && h.signal_ignore == 0x22, h.signal_mask);
	NEED(h.parent_team != 0, 0);
}

void child_random()
{
	const kaos_startup_header& h = self().startup.header();
	uint64_t* const w = words();
	__builtin_memcpy(w, h.random, sizeof h.random);
	w[4] = h.stack_base;
	w[5] = h.msg_page;
	w[6] = reinterpret_cast<uint64_t>(&h);
	w[7] = h.loader_base;
	NEED(call(self().named("report"), kPing, 8).status == KAOS_OK, 0);
}

// The block is what the launcher made it, for good: the team cannot write it, nor make it writable.
void child_sealed()
{
	const auto at = reinterpret_cast<uint64_t>(&self().startup.header());
	const uint64_t status = kcall(KAOS_SYS_VM_PROTECT, self().startup.slot(KAOS_SLOT_DOMAIN), at, 1,
	                              uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE)
	                            .status;
	NEED(status == KAOS_NO_RIGHTS, status);
	Line() << "writes the block";
	*reinterpret_cast<volatile uint32_t*>(at) = 0;
	NEED(false, 0);
}

// ---- Their parents -----------------------------------------------------------------------------

void rights()
{
	Launches l;
	launch::Request& r = l.request;
	const kaos_handle_t e = kcall(KAOS_SYS_ENDPOINT_CREATE, 0).r1;
	const kaos_handle_t b = kcall(KAOS_SYS_BADGE_MINT, e, 1).r1;
	const kaos_handle_t s = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	const char* const envp[] = {"HOME=/home"};
	r.cwd = "/home/config";
	r.envp = envp;
	r.envc = 1;
	r.umask = 027;
	r.launch_flags = 3;
	r.process_group = 77;
	r.signal_mask = 0x11;
	r.signal_ignore = 0x22;
	l.grant("more", b, KAOS_RIGHT_CALL, KAOS_KIND_BADGE);
	launch::MountSpec mounts[] = {{"/home", b, 1, 0, 7},
	                              {"/home/config", b, 5, KAOS_MOUNT_CREATE, 8}};
	r.mounts = mounts;
	r.mount_count = 2;
	// Kinds whose handles libroot does not look at: these are no pipe's, and lead to no file.
	launch::DescriptorSpec fds[] = {
	    {1,
		 KAOS_FD_LOG,
		 10,
		 0,
		 0,
		 2,
		 {{"", s, KAOS_RIGHT_RAISE, KAOS_KIND_SIGNAL}, {"", b, KAOS_RIGHT_CALL, KAOS_KIND_BADGE}}},
	    {2, KAOS_FD_LOG, 10, 0, 0, 0},
	    {9, KAOS_FD_NULL, 11, 1234, 0x400, 1, {{"", b, KAOS_RIGHT_CALL, KAOS_KIND_BADGE}}}};
	r.descriptors = fds;
	r.descriptor_count = 3;
	launch::Team t = l.start("run=slots");
	const int64_t code = l.end_of(t);
	NEED(code == 0, code);

	// What start() refuses.
	launch::Team none;
	mounts[1].path = "/home";
	NEED(l.try_start("", none) == KAOS_INVALID, 0);
	mounts[1].path = "/home/config";
	fds[1].fd = 1;
	NEED(l.try_start("", none) == KAOS_INVALID, 0);
	fds[1].fd = 2;
	fds[0].handle_count = launch::DescriptorSpec::kHandlesMax + 1;
	NEED(l.try_start("", none) == KAOS_INVALID, 0);
	NEED(none.domain == 0, none.domain);
}

void sealed()
{
	Launches l;
	launch::Team t = l.start("run=sealed");
	const int64_t code = l.end_of(t);
	NEED(code == int64_t{KAOS_EXIT_SIGNALED} + 11 || code == static_cast<int64_t>(KAOS_EXIT_FAULT),
	     code);
}

void random()
{
	constexpr uint32_t kTeams = 64, kWords = 8;
	static uint64_t seen[kTeams][kWords];
	Launches l;
	const kaos_handle_t e = kcall(KAOS_SYS_ENDPOINT_CREATE, 0).r1;
	l.grant("report", kcall(KAOS_SYS_BADGE_MINT, e, 1).r1, KAOS_RIGHT_CALL, KAOS_KIND_BADGE);
	uint64_t either = 0, both = ~uint64_t{0};
	uint32_t twice = 0;
	for (uint32_t i = 0; i < kTeams; i++) {
		launch::Team t = l.start("run=random");
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_RECV, e, 0, 0, 0, 0);
		NEED(r.status == KAOS_OK && kaos_meta_words(r.r2) == kWords, r.status);
		__builtin_memcpy(seen[i], words(), sizeof seen[i]);
		(void)kcall(KAOS_SYS_IPC_REPLY, r.r4, 0, 0);
		NEED(l.end_of(t) == 0, i);
		for (uint32_t w = 0; w < kWords; w++) {
			for (uint32_t n = 0; n < i; n++) {
				// The seed's words never. An address has 2^24 places, so one of the 8,064 pairs
				// is equal in one run of 2,000; two are in one of some millions.
				const bool same = seen[n][w] == seen[i][w];
				twice += same ? 1 : 0;
				NEED(!same || (w >= 4 && twice < 2), w);
			}
		}
		either |= seen[i][4]; // the stack
		both &= seen[i][4];
	}
	// 38 bits of address, less the page: each of the upper ones was 0 once and 1 once.
	const uint64_t moved = (either & ~both) >> 12 & 0xFFFFF;
	NEED(moved == 0xFFFFF, moved);
}

[[maybe_unused]] uint64_t frames()
{
	kaos_domain_info d{};
	(void)kaos_syscall(KAOS_SYS_DOMAIN_INFO, self().startup.slot(KAOS_SLOT_DOMAIN),
	                   reinterpret_cast<uint64_t>(&d), 0, 0, 0, 0);
	return d.frames_used;
}

// Each call of a launch fails in turn, many times over, so that a handle left behind at one of them
// makes the table grow.
void undo()
{
#if defined(KAOS_KCALL_HOOK)
	Launches l;
	uint64_t before = 0;
	uint32_t calls = 0;
	for (uint32_t round = 0; round < 24; round++) {
		for (uint32_t at = 1;; at++) {
			launch::Team t;
			g_calls = 0;
			g_fail_at = at;
			const uint64_t status = l.try_start("exit=0", t);
			g_fail_at = 0;
			if (status == KAOS_OK) { // there was no such call
				NEED(l.end_of(t) == 0, at);
				calls = at - 1;
				break;
			}
			NEED(status == KAOS_NO_MEMORY && t.domain == 0, status);
		}
		if (round == 0) { // the tables have their size now
			before = frames();
		}
	}
	uint64_t after = frames();
	for (uint32_t i = 0; i < 1000 && after > before; i++) {
		pause_ms(1);
		after = frames();
	}
	Line() << calls << " calls failed in turn";
	NEED(calls > 25, calls);
	NEED(after <= before, after - before);
#endif
}

// debug_server or syslog_daemon is in its back-off: a launch does not wait for it, and a fault
// still ends its team.
void without()
{
	pause_ms(8'500); // four failures: at 0, 1, 3 and 7 s; the next start is at 15 s
	Launches l;
	l.request.syslog = {self().startup.slot(KAOS_SLOT_SYSLOG)};
	l.request.debug = {self().named("service:debug_server")};
	if (l.request.debug.badge == 0) {
		l.request.debug = {self().startup.slot(KAOS_SLOT_DEBUG)};
	}
	const uint64_t from = now();
	launch::Team t = l.start("crash");
	const uint64_t launched = now();
	NEED(!t.no_log && !t.no_debug, t.no_debug);
	const int64_t code = l.end_of(t);
	NEED(launched - from < 1'000'000'000, launched - from);
	NEED(now() - launched < 1'000'000'000, now() - launched);
	NEED(code == int64_t{KAOS_EXIT_SIGNALED} + 11, code);
}

// One that runs and never receives: 2 s each, and the team starts without.
void hanging()
{
	Launches l;
	l.request.syslog = {self().startup.slot(KAOS_SLOT_SYSLOG)};
	l.request.debug = {self().named("service:debug_server")};
	const uint64_t from = now();
	launch::Team t = l.start("exit=5");
	const uint64_t took = now() - from;
	NEED(t.no_log && t.no_debug, t.no_debug);
	NEED(took > 3'900'000'000 && took < 4'500'000'000, took);
	const int64_t code = l.end_of(t);
	NEED(code == 5, code);
}

// A program that crashes over and over.
void storm()
{
	Launches l;
	l.request.syslog = {self().startup.slot(KAOS_SLOT_SYSLOG)};
	l.request.debug = {self().named("service:debug_server")};
	for (uint32_t i = 0; i < 100; i++) {
		launch::Team t = l.start("crash");
		NEED(!t.no_debug && !t.no_log, i);
		const int64_t code = l.end_of(t);
		NEED(code == int64_t{KAOS_EXIT_SIGNALED} + 11, code);
	}
	NEED(call(l.request.debug.badge, KAOS_SERVER_PROBE).status == KAOS_OK, 0);
}

} // namespace

const Scenario kLaunchScenarios[] = {
    {"slots", child_slots},    {"random", child_random},    {"launch-rights", rights},
    {"launch-random", random}, {"launch-sealed", sealed},   {"sealed", child_sealed},
    {"launch-undo", undo},     {"launch-without", without}, {"launch-hanging", hanging},
    {"storm", storm},          {nullptr, nullptr}};

} // namespace scenario
