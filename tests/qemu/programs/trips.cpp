// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The round trip between two domains, counted and timed (LLD-02.2 §8.3, §8.4). A debug kernel
// counts each core's calls and switches at the support page's 0xC00: with a server that waits on
// the core its client leaves, a trip is two of each, exactly. The times are QEMU's: INFO.
#include "loader.hpp"
#include "trippeer.hpp"

#include <kaos/abi/rights.h>

using namespace p1;

const char* const p1::kProgram = "trips";

namespace {

constexpr u64 kTrips = 10'000;
constexpr u32 kRuns = 8;
constexpr u64 kNoCall = 1000; // a number no call has

kaos_handle_t g_door;
volatile u64* g_page;

struct Counts {
	u64 calls = 0, switches = 0;
};
Counts counts()
{
	const auto* const w = reinterpret_cast<const u64*>(g_support->reserved4);
	Counts c;
	for (u64 i = 0; i < g_support->cores_online; i++) {
		c.calls += __atomic_load_n(&w[2 * i], __ATOMIC_RELAXED);
		c.switches += __atomic_load_n(&w[2 * i + 1], __ATOMIC_RELAXED);
	}
	return c;
}

bool trip(u64 tag, u64 meta)
{
	const kaos_sysret r = call_short(KAOS_SYS_IPC_CALL, g_door, tag, meta);
	return r.status == KAOS_OK && r.r1 == tag && kaos_meta_words(r.r2) == kaos_meta_words(meta);
}
u64 empty_trips(u64 n)
{
	bool ok = true;
	const u64 t0 = now();
	for (u64 i = 0; i < n; i++) {
		ok = trip(kTrip, 0) && ok;
	}
	const u64 t = now() - t0;
	check(ok, "an answer");
	return t;
}
u64 no_calls(u64 n)
{
	const u64 t0 = now();
	for (u64 i = 0; i < n; i++) {
		(void)call(kNoCall);
	}
	return now() - t0;
}
// 8 words, the last 3 capabilities, each way. What the closes take is not counted.
u64 full_trips(u64 n)
{
	static kaos_handle_t mine[3], back[3 * kBatch];
	for (kaos_handle_t& h : mine) {
		h = h != 0 ? h : call(KAOS_SYS_SIGNAL_CREATE).r1;
	}
	u64 t = 0;
	for (u64 done = 0; done < n;) {
		u32 got = 0;
		for (u32 k = 0; k < kBatch && done < n; k++, done++) {
			for (u32 i = 0; i < 3; i++) {
				g_page[5 + i] = mine[i];
			}
			const u64 t0 = now();
			const bool ok = trip(kTrip, kaos_meta(8, 3));
			t += now() - t0;
			if (!ok) {
				check(false, "an answer with capabilities");
				return t;
			}
			for (u32 i = 0; i < 3; i++) {
				back[got++] = g_page[5 + i];
			}
		}
		while (got != 0) {
			close(back[--got]);
		}
		check(trip(kClose, 0), "the server's closes");
	}
	return t;
}

// The median and the longest of kRuns runs, in ns for each of its `n`.
template <class Run> void time(const char* name, u64 target, u64 n, Run run)
{
	u64 ns[kRuns];
	for (u32 i = 0; i < kRuns; i++) {
		const u64 v = kaos_ticks_to_ns(g_support, run(n)) / n;
		u32 at = i;
		for (; at != 0 && ns[at - 1] > v; at--) {
			ns[at] = ns[at - 1];
		}
		ns[at] = v;
	}
	Line line;
	line << "INFO " << name;
	if (target != 0) {
		line << " target=" << target << "ns";
	}
	line << " measured=" << (ns[kRuns / 2 - 1] + ns[kRuns / 2]) / 2 << "ns max=" << ns[kRuns - 1]
	     << "ns n=" << u64{kRuns};
}

} // namespace

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 /*others*/)
{
	g_start = start;
	g_support = support;
	g_page = reinterpret_cast<volatile u64*>(start->msg_page);
	Loader l;
	const kaos_sysret door = call(KAOS_SYS_ENDPOINT_CREATE, 0);
	Child c;
	if (!l.open() || door.status != KAOS_OK ||
	    l.load("system/test/trippeer", KAOS_AUTH_LOG, c) != nullptr) {
		give_up("no server");
	}
	g_door = door.r1;
	c.start->word[kDoor] = Loader::grant(c, g_door, KAOS_RIGHT_REPLY);
	check(Loader::start(c, KAOS_INIT_PRIORITY, true), "the server did not start");
	(void)empty_trips(1000); // the server waits, and where the first trip left it
	const Counts before = counts();
	(void)empty_trips(kTrips);
	const Counts after = counts();
	const u64 calls = after.calls - before.calls, switches = after.switches - before.switches;
	const bool exact = calls == 2 * kTrips && switches == 2 * kTrips;
	check(exact, "the entries or the switches of a round trip");
	Line() << "trips: trips=" << kTrips << " entries=" << calls << " switches=" << switches;
	// Two cores have a thread each, which is all either goes on with.
	const bool apart = switches < kTrips;
	time("null_syscall", 150, 10 * kTrips, no_calls);
	time(apart ? "ipc_rt_cross_core" : "ipc_rt_same_core", 2000, kTrips, empty_trips);
	time(apart ? "ipc_rt_cross_core_8w3c" : "ipc_rt_same_core_8w3c", 0, kTrips / 10, full_trips);
	check(trip(kEnd, 0), "the end");
	check(Loader::finish(c) == 0, "the server found something wrong");
	Line() << "trips: selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	exit(g_bad);
}
