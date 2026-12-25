// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What libsys-host promises beyond the calls themselves (LLD-12.2 §8). The program is probe.cpp.
#include "h3_test.hpp"
#include "programs/probe.hpp"

#include <chrono>
#include <crucible/host/kernel.hpp>
#include <filesystem>
#include <kaos/abi/calls.h>
#include <kaos/abi/ipc.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/syscall.h>
#include <random>
#include <unistd.h>

using namespace kaos::hosttest;
using kaos::syshost::Build;
using kaos::syshost::kBuild;
using std::uint64_t;

namespace {

StartSet words(uint64_t mode, uint64_t arg = 0)
{
	StartSet set;
	set.authorities = KAOS_AUTH_LOG | KAOS_AUTH_REALTIME;
	set.words = {mode, arg};
	return set;
}
Options plain()
{
	Options o;
	o.echo = env("KAOS_H3_ECHO") != nullptr;
	const char* wall = env("KAOS_H3_WALL"); // seconds, for a quick look
	o.wall_limit = wall != nullptr ? std::strtoull(wall, nullptr, 10) * 1'000'000'000
	               : env("KAOS_H3_FLAW") != nullptr ? 4'000'000'000
	                                                : 40'000'000'000;
	return o;
}
bool ok(SysHost& s)
{
	return s.log().find("selftest=ok") != std::string::npos;
}
// One probe, from its start to its end.
void run(kaos::ktest::Context& kt_, const Options& o, uint64_t mode, uint64_t arg = 0)
{
	SysHost s(o);
	const ExitStatus e = s.wait(s.start("probe", words(mode, arg)));
	std::printf("%s", s.log().c_str());
	CHECK(e.code == 0);
	CHECK(ok(s));
	CHECK(s.gave_up() == 0);
	CHECK(fine(s));
}

} // namespace

KTEST_CASE(port, fill_flush)
{
	Options o = plain();
	o.flaws.flush_lost = flaw("flush-lost");
	run(kt_, o, probe::kFillFlush);
}
KTEST_CASE(port, dirty)
{
	Options o = plain();
	o.flaws.writable_early = flaw("writable-early");
	SysHost s(o);
	const Team t = s.start("probe", words(probe::kDirty));
	s.wait_log("selftest=");
	CHECK(ok(s));
	for (uint64_t i = 0; i < probe::kDirtyPages; i++) {
		s.clean(t, probe::kDirtyVa + i * 4096);
	}
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	uint64_t wrong = 0;
	for (uint64_t i = 0; i < probe::kDirtyPages; i++) {
		const uint64_t e = s.pte(t, probe::kDirtyVa + i * 4096);
		wrong +=
		    (e & kaos::crucible::PTE_A) == 0 || ((e & kaos::crucible::PTE_D) != 0) != (i % 3 == 0)
		        ? 1
				: 0;
	}
	CHECK_MSG(wrong == 0, "D is not set for the pages written, and only for those");
	CHECK(fine(s));
}
KTEST_CASE(port, max_map)
{
	Options o = plain();
	o.ram = uint64_t{1} << 30;
	o.flaws.max_maps = 1000;
	o.flaws.program = flaw("no-flush-on-full") ? kaos::syshost::kFlawNoFlushOnFull : 0;
	run(kt_, o, probe::kMaxMap, 100'000);
}
KTEST_CASE(port, private_memory)
{
	Options o = plain();
	o.flaws.no_foreign_word = flaw("no-foreign-word");
	run(kt_, o, probe::kPrivate);
}
KTEST_CASE(port, preempt)
{
	run(kt_, plain(), probe::kPreempt, 12);
}
KTEST_CASE(port, preempt_malloc)
{
	Options o = plain();
	o.cores = 1;
	o.flaws.program = flaw("no-pc-test") ? kaos::syshost::kFlawNoPcTest : 0;
	run(kt_, o, probe::kInversion, kBuild == Build::Plain ? 300 : 30);
}
KTEST_CASE(port, chaos)
{
	Options o = plain();
	o.chaos = std::random_device()();
	run(kt_, o, probe::kPreempt, 8);
	run(kt_, o, probe::kFillFlush);
}
KTEST_CASE(port, resume_at)
{
	Options o = plain();
	o.flaws.resume_ignored = flaw("resume-ignored");
	run(kt_, o, probe::kResumeAt);
}
KTEST_CASE(port, warp)
{
	Options o = plain();
	o.clock = flaw("real-clock") ? ClockMode::Real : ClockMode::Warp;
	const auto t0 = std::chrono::steady_clock::now();
	run(kt_, o, probe::kTimers);
	CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(10));
}
KTEST_CASE(port, manual_clock)
{
	Options o = plain();
	o.clock = ClockMode::Manual;
	SysHost s(o);
	const Team t = s.start("probe", words(probe::kTimers));
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	CHECK(s.log().empty());
	for (uint32_t i = 0; i < 100 && s.log().empty(); i++) {
		s.advance(10'000'000'000);
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	CHECK(s.wait(t).code == 0);
	CHECK(ok(s) && fine(s));
}
// A store to nowhere: the program's bug, or for a test that asks, a fault as KaOS has it.
KTEST_CASE(port, foreign_fault)
{
	if (kBuild == Build::Tsan) {
		return; // TSan has no shadow for such an address
	}
	for (const bool deliver : {true, false}) {
		Options o = plain();
		o.foreign_faults = deliver ? Options::Deliver : Options::Fail;
		SysHost s(o);
		CHECK(uint64_t(s.wait(s.start("probe", words(probe::kNull, 0x1230))).code) ==
		      KAOS_EXIT_FAULT);
		s.end_all();
		CHECK(s.failures().empty() == deliver);
	}
}
// The test as a client of a server.
KTEST_CASE(port, enter)
{
	SysHost s(plain());
	uint64_t right = 0;
	s.enter([&] {
		const kaos_handle_t e = kaos_syscall(KAOS_SYS_ENDPOINT_CREATE, 0, 0, 0, 0, 0, 0).r1;
		const kaos_handle_t b = kaos_syscall(KAOS_SYS_BADGE_MINT, e, 1, 0, 0, 0, 0).r1;
		StartSet set = words(0);
		set.handles = {{e, KAOS_RIGHTS_COMMON | KAOS_RIGHT_REPLY}};
		set.words = {0, 100};
		(void)s.start("probe", set);
		(void)kaos_syscall(KAOS_SYS_CAP_CLOSE, e, 0, 0, 0, 0, 0);
		for (uint64_t n = 0; n < 100; n++) {
			const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, b, 1000 + n, 0, 0, 0);
			right += r.status == KAOS_OK && r.r1 == 1001 + n ? 1 : 0;
		}
		// Its own memory, and the window's.
		kaos_domain_info i{};
		right += kaos_syscall(KAOS_SYS_DOMAIN_INFO, s.start_info()->domain,
		                      reinterpret_cast<uint64_t>(&i), 0, 0, 0, 0)
		                         .status == KAOS_OK &&
		                 i.live_threads == 1 && s.support()->cores_online == 4
		             ? 1
					 : 0;
	});
	CHECK(right == 101);
	CHECK(fine(s));
}
// What a call costs from one thread, with nobody to wait for (a measurement: Q-LLD-12.2.2).
KTEST_CASE(port, call_cost)
{
	SysHost s(plain());
	(void)s.start("probe", words(probe::kCallCost));
	s.wait_log("selftest=");
	std::printf("%s", s.log().c_str());
	CHECK(ok(s) && fine(s));
}
KTEST_CASE(port, load)
{
	constexpr uint32_t kDomains = 8;
	constexpr uint64_t kCalls = 500;
	const auto t0 = std::chrono::steady_clock::now();
	SysHost s(plain());
	std::vector<Team> teams;
	s.enter([&] {
		kaos_handle_t e[kDomains], b[kDomains];
		for (uint32_t i = 0; i < kDomains; i++) {
			e[i] = kaos_syscall(KAOS_SYS_ENDPOINT_CREATE, 0, 0, 0, 0, 0, 0).r1;
			b[i] = kaos_syscall(KAOS_SYS_BADGE_MINT, e[i], 1, 0, 0, 0, 0).r1;
		}
		for (uint32_t i = 0; i < kDomains; i++) {
			StartSet set = words(0);
			set.handles = {{e[i], KAOS_RIGHTS_COMMON | KAOS_RIGHT_REPLY},
			               {b[(i + 1) % kDomains], KAOS_RIGHT_GRANT | KAOS_RIGHT_CALL}};
			set.words = {kCalls};
			teams.push_back(s.start("probe", set));
		}
	});
	const auto t1 = std::chrono::steady_clock::now();
	for (const Team t : teams) {
		CHECK(s.wait(t).code == 0);
	}
	const auto t2 = std::chrono::steady_clock::now();
	CHECK(fine(s));
	const auto us = [](auto d) {
		return (long long)std::chrono::duration_cast<std::chrono::microseconds>(d).count();
	};
	std::printf("load: start %lld us, %llu calls %lld us, gave up %u\n", us(t1 - t0),
	            (unsigned long long)kDomains * kCalls, us(t2 - t1), s.gave_up());
	CHECK(s.gave_up() == 0);
}

// ---- Ends ---------------------------------------------------------------------------------------

constexpr uint32_t kKills = kBuild == Build::Plain ? 1000 : 200;
KTEST_CASE(ends, kill)
{
	Options o = plain();
	o.wall_limit = o.wall_limit > 4'000'000'000 ? 100'000'000'000 : o.wall_limit;
	o.flaws.reap_late = flaw("reap-late");
	SysHost s(o);
	std::mt19937 rng(std::random_device{}());
	const uint32_t rounds = o.flaws.reap_late ? 8 : kKills;
	std::vector<Team> teams(4);
	for (uint32_t n = 0; n < rounds; n += 4) {
		for (Team& t : teams) {
			t = s.start("probe", words(probe::kBusy));
		}
		// Anything from before their processes are there to all threads at work.
		std::this_thread::sleep_for(std::chrono::microseconds(rng() % 12'000));
		for (const Team t : teams) {
			s.kill(t);
		}
		for (const Team t : teams) {
			(void)s.wait(t);
		}
	}
	CHECK(fine(s));
}
KTEST_CASE(ends, crash_flush)
{
	Options o = plain();
	o.wall_limit = o.wall_limit > 4'000'000'000 ? 100'000'000'000 : o.wall_limit;
	o.flaws.dead_ignored = flaw("dead-ignored");
	SysHost s(o);
	std::vector<Team> teams(4);
	uint32_t seen = 0, n = 0;
	for (; n < kKills; n += 4) {
		for (uint32_t i = 0; i < 4; i++) {
			teams[i] = s.start("probe", words(probe::kAbort, n * 7 % 300 + i * 31));
		}
		for (const Team t : teams) {
			(void)s.wait(t);
		}
		const std::string f = s.failures();
		for (std::size_t at = 0; (at = f.find("ended by itself", at)) != std::string::npos; at++) {
			seen++;
		}
	}
	std::printf("crash_flush: %u of %u reported\n", seen, n);
	CHECK(seen == n);
	CHECK(fine(s));
}
KTEST_CASE(ends, finish)
{
	if (kBuild != Build::Asan) {
		return; // there is no leak check
	}
	for (const bool lose : {true, false}) {
		Options o = plain();
		o.flaws.no_finish = flaw("no-finish");
		SysHost s(o);
		(void)s.start("probe", words(lose ? probe::kLeak : probe::kClean));
		s.wait_log("selftest=");
		s.end_all();
		const std::string f = s.failures();
		CHECK_MSG((f.find("probe leaks") != std::string::npos &&
		           f.find("1234 byte(s)") != std::string::npos) == lose,
		          "a leak that was not reported, or none that was");
		CHECK(lose || f.empty());
	}
}
// A program that is killed has written its coverage profile.
KTEST_CASE(ends, covered)
{
	if (kBuild != Build::Plain) {
		return; // nobody measures coverage there, and the profile's writer is no friend of TSan
	}
	const std::string file =
	    (std::filesystem::temp_directory_path() / ("kaos-h3-" + std::to_string(getpid()))).string();
	// NOLINTNEXTLINE(concurrency-mt-unsafe): no SysHost is there, so no other thread
	(void)setenv("LLVM_PROFILE_FILE", file.c_str(), 1);
	Options o = plain();
	o.flaws.no_finish = flaw("no-finish");
	{
		SysHost s(o);
		(void)s.start("covered", words(probe::kClean));
		s.wait_log("selftest=");
		CHECK(fine(s));
	}
	std::error_code none;
	const auto bytes = std::filesystem::file_size(file, none);
	CHECK_MSG(!none && bytes > 1000, "no coverage profile");
	std::filesystem::remove(file, none);
	// NOLINTNEXTLINE(concurrency-mt-unsafe): no SysHost is there, so no other thread
	(void)unsetenv("LLVM_PROFILE_FILE");
}
KTEST_CASE(ends, crash)
{
	if (kBuild != Build::Asan) {
		return;
	}
	for (const bool over : {true, false}) {
		SysHost s(plain());
		(void)s.wait(s.start("probe", words(probe::kOverrun, over ? 1 : 0)));
		s.end_all();
		const std::string f = s.failures();
		CHECK((f.find("heap-buffer-overflow") != std::string::npos) == over);
		CHECK(over || (f.empty() && ok(s)));
	}
}

// ---- TSan (§4.10)
// ---------------------------------------------------------------------------------

namespace {

bool races(uint64_t mode, uint64_t arg, uint32_t edges_off = 0)
{
	// NOLINTNEXTLINE(concurrency-mt-unsafe): no SysHost is there, so no other thread
	(void)setenv("TSAN_OPTIONS", "symbolize=0", 1); // the programs': names take a second a report
	Options o = plain();
	o.flaws.edges_off = edges_off;
	SysHost s(o);
	(void)s.wait(s.start("probe", words(mode, arg)));
	s.end_all();
	const std::string f = s.failures();
	const bool race = f.find("ThreadSanitizer: data race") != std::string::npos;
	if (race != (edges_off != 0) && mode == probe::kEdges) {
		std::printf("scene %u, without %x:\n%s\n%s", uint32_t(arg), edges_off, f.c_str(),
		            s.log().c_str());
	}
	return race;
}

} // namespace

KTEST_CASE(tsan, edges)
{
	if (kBuild != Build::Tsan) {
		return;
	}
	// Each scene's two rows, as rt.cpp numbers them.
	constexpr uint32_t kRows[7][2] = {{0, 1}, {0, 2}, {3, 6}, {5, 4}, {7, 8}, {11, 12}, {9, 10}};
	for (uint64_t scene = 0; scene < 7; scene++) {
		CHECK_MSG(!races(probe::kEdges, scene), "a correct program is reported");
		for (const uint32_t row : kRows[scene]) {
			CHECK_MSG(races(probe::kEdges, scene, 1U << row), "a row is not needed");
		}
	}
}
KTEST_CASE(tsan, race)
{
	if (kBuild != Build::Tsan) {
		return;
	}
	CHECK(races(probe::kRace, 0));
	CHECK(!races(probe::kRace, 1));
}
