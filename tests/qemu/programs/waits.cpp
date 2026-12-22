// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Signals and wait sets on real cores (LLD-02.9 §8.3): eight threads that share out one bit's
// raises, 63 signals in one set, a server that sleeps on its endpoint through a set, and the ends
// of what others wait on.
#include "p1.hpp"

#include <initializer_list>
#include <kaos/abi/ipc.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>

using namespace p1;

const char* const p1::kProgram = "waits";

namespace {

constexpr u32 kWorkers = 8, kRaises = 1000, kPairRounds = 1000, kSources = 63, kCalls = 200;
constexpr u64 kStack = 2 * kPage;
constexpr u64 kWork = 1, kStop = 2;

alignas(16) u8 g_stacks[kWorkers][kStack];
kaos_handle_t g_work, g_taken;
u32 g_took[kWorkers], g_wrong;

void wrong()
{
	__atomic_fetch_add(&g_wrong, 1, __ATOMIC_RELAXED);
}
kaos_handle_t made(const kaos_sysret& r, const char* what)
{
	if (r.status != KAOS_OK) {
		give_up(what);
	}
	return r.r1;
}
kaos_handle_t signal()
{
	return made(call(KAOS_SYS_SIGNAL_CREATE), "signal_create");
}
kaos_handle_t set()
{
	return made(call(KAOS_SYS_WAITSET_CREATE), "waitset_create");
}
u64 raise(kaos_handle_t s, u64 bits)
{
	return call(KAOS_SYS_SIGNAL_RAISE, s, bits).status;
}
u64 watch(kaos_handle_t set, kaos_handle_t source, u64 mask, u64 cookie)
{
	return call(KAOS_SYS_WAITSET_WATCH, set, source, mask, cookie).status;
}
kaos_sysret gather(kaos_handle_t set, kaos_wait_event* out, u64 max, u64 deadline = 0)
{
	return call(KAOS_SYS_WAITSET_WAIT, set, reinterpret_cast<u64>(out), max, deadline);
}
kaos_handle_t thread(u32 n, void (*body)(u64), u64 arg)
{
	kaos_thread_args a{};
	a.sched = g_start->sched;
	a.pc = reinterpret_cast<u64>(body);
	a.sp = reinterpret_cast<u64>(g_stacks[n] + kStack);
	a.arg0 = arg;
	const kaos_handle_t t = made(
	    call(KAOS_SYS_THREAD_CREATE, g_start->domain, reinterpret_cast<u64>(&a)), "thread_create");
	check(call(KAOS_SYS_THREAD_START, t).status == KAOS_OK, "thread_start");
	return t;
}

[[noreturn]] void worker(u64 me)
{
	for (;;) {
		const kaos_sysret r = call(KAOS_SYS_SIGNAL_WAIT, g_work, kWork | kStop);
		const bool stop = r.status != KAOS_OK || r.r1 != kWork;
		g_took[me] += stop ? 0 : 1;
		if (raise(g_taken, kWork) != KAOS_OK) {
			wrong();
		}
		if (stop) {
			exit(r.status == KAOS_OK && r.r1 == kStop ? 0 : 1);
		}
	}
}

// Each raise is one worker's, whichever.
u32 work_queue()
{
	g_work = signal();
	g_taken = signal();
	kaos_handle_t t[kWorkers];
	for (u32 i = 0; i < kWorkers; i++) {
		t[i] = thread(i, worker, i);
	}
	for (u32 i = 0; i < kRaises + kWorkers; i++) {
		check(raise(g_work, i < kRaises ? kWork : kStop) == KAOS_OK, "a raise");
		check(call(KAOS_SYS_SIGNAL_WAIT, g_taken, kWork).status == KAOS_OK, "a wait");
	}
	u32 took = 0;
	for (u32 i = 0; i < kWorkers; i++) {
		check(wait(t[i]) == 0, "a worker");
		close(t[i]);
		took += g_took[i];
	}
	close(g_work);
	close(g_taken);
	return took;
}

u32 sixty_three()
{
	kaos_handle_t s[kSources + 1];
	const kaos_handle_t w = set();
	for (u32 i = 0; i <= kSources; i++) {
		s[i] = signal();
		check(watch(w, s[i], ~u64{0}, i) == (i < kSources ? KAOS_OK : KAOS_LIMIT), "a watch");
	}
	for (u32 i = 0; i < kSources; i++) {
		check(raise(s[i], i + 1) == KAOS_OK, "a raise of one of many");
	}
	u32 events = 0, waits = 0;
	kaos_wait_event ev[KAOS_WAITSET_MAX_EVENTS];
	for (kaos_sysret r = gather(w, ev, 8, 1); r.status == KAOS_OK; r = gather(w, ev, 8, 1)) {
		waits++;
		for (u32 i = 0; i < r.r1; i++) {
			check(ev[i].cookie == events && ev[i].bits == events + 1 && ev[i].flags == 0,
			      "an event");
			events++;
		}
	}
	check(waits == 8, "63 events in 8 calls");
	for (const kaos_handle_t h : s) {
		close(h); // each registered one leaves its last event
	}
	u32 dead = 0;
	while (dead < kSources) {
		const kaos_sysret r = gather(w, ev, 8);
		if (r.status != KAOS_OK) {
			break;
		}
		for (u32 i = 0; i < r.r1; i++) {
			dead += (ev[i].flags & KAOS_WAIT_EVENT_DEAD) != 0;
		}
	}
	check(dead == kSources, "the last events");
	check(gather(w, ev, 8, 1).status == KAOS_WOULD_BLOCK, "an event after the last");
	close(w);
	return events;
}

struct Pair {
	kaos_handle_t there, back;
};
Pair g_pair;
[[noreturn]] void ponger(u64)
{
	const kaos_handle_t w = set();
	if (watch(w, g_pair.there, 1, 0) != KAOS_OK) {
		wrong();
	}
	kaos_wait_event ev[1];
	for (u32 i = 0; i < kPairRounds; i++) {
		if (gather(w, ev, 1).status != KAOS_OK || raise(g_pair.back, 1) != KAOS_OK) {
			wrong();
		}
	}
	close(w);
	exit(0);
}
// Two threads that wake each other through a set each.
void ping_pong()
{
	g_pair = {signal(), signal()};
	const kaos_handle_t w = set(), t = thread(0, ponger, 0);
	check(watch(w, g_pair.back, 1, 0) == KAOS_OK, "a watch");
	kaos_wait_event ev[1];
	for (u32 i = 0; i < kPairRounds; i++) {
		check(raise(g_pair.there, 1) == KAOS_OK && gather(w, ev, 1).status == KAOS_OK, "a round");
	}
	check(wait(t) == 0, "the other side");
	for (const kaos_handle_t h : {w, t, g_pair.there, g_pair.back}) {
		close(h);
	}
}

kaos_handle_t g_endpoint;
[[noreturn]] void client(u64)
{
	for (u32 i = 0; i < kCalls; i++) {
		const kaos_sysret r = call_short(KAOS_SYS_IPC_CALL, g_endpoint, i);
		if (r.status != KAOS_OK || r.r1 != i + 1) {
			wrong();
		}
	}
	exit(0);
}
// A server that only polls its endpoint, and sleeps on a set (LLD-02.2 §4.10).
u32 served()
{
	g_endpoint = made(call(KAOS_SYS_ENDPOINT_CREATE), "endpoint_create");
	const kaos_handle_t w = set();
	check(watch(w, g_endpoint, KAOS_WS_READABLE, 0) == KAOS_OK, "a watch of an endpoint");
	const kaos_handle_t t[2] = {thread(0, client, 0), thread(1, client, 0)};
	u32 calls = 0;
	kaos_wait_event ev[1];
	while (calls < 2 * kCalls && gather(w, ev, 1).status == KAOS_OK) {
		for (;;) {
			const kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, g_endpoint, 1);
			if (r.status != KAOS_OK) {
				break;
			}
			calls++;
			check(call(KAOS_SYS_IPC_REPLY, r.r4, r.r1 + 1).status == KAOS_OK, "a reply");
		}
	}
	for (const kaos_handle_t h : t) {
		check(wait(h) == 0, "a client");
		close(h);
	}
	close(g_endpoint);
	close(w);
	return calls;
}

[[noreturn]] void sleeper(u64 w)
{
	kaos_wait_event ev[1];
	exit(gather(w, ev, 1).status);
}
void ends()
{
	const kaos_handle_t s = signal(), w = set();
	const u64 soon = now() * 1'000'000'000 / g_support->timebase_hz + 2'000'000;
	kaos_wait_event ev[1];
	check(call(KAOS_SYS_SIGNAL_WAIT, s, 1, soon).status == KAOS_TIMED_OUT, "a signal's deadline");
	check(gather(w, ev, 1, soon + 2'000'000).status == KAOS_TIMED_OUT, "a set's deadline");
	check(gather(w, ev, 1, 1).status == KAOS_WOULD_BLOCK, "a poll");
	const auto* text = reinterpret_cast<const kaos_wait_event*>(&_start);
	check(raise(s, 1) == KAOS_OK && watch(w, s, 1, 9) == KAOS_OK, "a watch");
	check(gather(w, const_cast<kaos_wait_event*>(text), 1, 1).status == KAOS_BAD_ADDRESS,
	      "a buffer in the program's text");
	check(gather(w, ev, 1, 1).status == KAOS_OK && ev->cookie == 9, "an event kept");
	const kaos_handle_t t = thread(0, sleeper, w);
	for (u32 i = 0; i < 50; i++) {
		yield();
	}
	close(w);
	const std::int64_t code = wait(t);
	check(code == KAOS_REVOKED || code == KAOS_BAD_HANDLE, "a set that ended");
	close(t);
	close(s);
}

} // namespace

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 /*others*/)
{
	g_start = start;
	g_support = support;
	const u32 took = work_queue();
	const u32 events = sixty_three();
	ping_pong();
	const u32 calls = served();
	ends();
	check(g_wrong == 0, "a thread");
	Line() << "waits: took=" << took << " events=" << events << " rounds=" << kPairRounds
	       << " calls=" << calls << " selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	exit(g_bad);
}
