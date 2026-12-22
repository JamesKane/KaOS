// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A first program that loads others from the boot image (LLD-01.7 §4.5): several of one file at
// once, some killed, one that is not a program; and every frame they cost comes back.
#include "loader.hpp"

#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>

using namespace p1;

const char* const p1::kProgram = "spawn";

namespace {

constexpr u64 kRounds = 10, kAtOnce = 4;
constexpr u64 kFirst = 100;                   // the children's numbers
constexpr u32 kPriority = KAOS_INIT_PRIORITY; // it yields as it waits, which is to its equals
constexpr std::int64_t kKilled = -77;

// The children end on the reclaim threads: 10 s for all of it to come back.
bool settles(u64 frames)
{
	const u64 end = now() + 10 * u64{g_support->timebase_hz};
	while (frames_used() != frames) {
		if (now() > end) {
			return false;
		}
		yield();
	}
	return true;
}

void run_round(Loader& l, u32 round, u64& cost)
{
	Child c[kAtOnce], stuck;
	const u32 want = u32{KAOS_AUTH_LOG} | KAOS_AUTH_RESERVE; // it has not got the second
	const u64 before = frames_used();
	for (u32 i = 0; i < kAtOnce; i++) {
		if (const char* why = l.load("system/test/child", want, c[i]); why != nullptr) {
			Line() << "spawn: refused system/test/child: " << why;
			give_up("no child");
		}
		cost = i == 0 ? frames_used() - before : cost;
		c[i].start->word[0] = kFirst + round * kAtOnce + i;
	}
	check(l.load("system/test/child", 0, stuck) == nullptr, "the child to kill");
	for (Child& x : c) {
		check(Loader::start(x, kPriority, true), "a child did not start");
	}
	// Its handles would hold its domain until the reap (M11.death): it gets none.
	check(Loader::start(stuck, kPriority, false), "the child to kill did not start");
	for (u32 i = 0; i < kAtOnce; i++) {
		check(Loader::finish(c[i]) == std::int64_t(kFirst + round * kAtOnce + i), "an exit code");
	}
	check(call(KAOS_SYS_THREAD_CTL, KAOS_THREAD_OP_KILL, stuck.thread, u64(kKilled)).status ==
	          KAOS_OK,
	      "the kill");
	check(Loader::finish(stuck) == kKilled, "the killed child's code");
}

} // namespace

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 /*others*/)
{
	g_start = start;
	g_support = support;
	Loader l;
	if (!l.open()) {
		give_up("no image");
	}
	u64 cost = 0, frames = 0;
	bool back = true;
	for (u32 round = 0; round < kRounds; round++) {
		run_round(l, round, cost);
		if (round == 0) { // this program's own tables grow once; then nothing may
			const u64 end = now() + g_support->timebase_hz;
			while (now() < end) {
				yield();
			}
			frames = frames_used();
		}
		back = back && settles(frames);
	}
	check(back, "a child's frames did not come back");
	// Its text and constants, more than 64 pages, are the image's.
	check(cost < 64, "a child costs its file's pages");
	Child none;
	const char* why = l.load("system/boot/hello", 0, none);
	check(why != nullptr, "a text file was loaded");
	check(settles(frames), "a refused file's frames did not come back");
	Line() << "spawn: children=" << kRounds * kAtOnce << " killed=" << kRounds << " frames=" << cost
	       << " refused=" << (why != nullptr ? why : "nothing")
	       << " selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	exit(g_bad);
}
