// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Budgets (LLD-02.5 §4.3, §4.6, §4.8). Threads that would run for ever on one context with 10 ms in
// 50 get that much together, period after period. And a domain is reaped though every core has
// real-time threads that never sleep: the reclaim threads have their share before those.
#include "addrpeer.hpp"

#include <kaos/abi/structs.h>

using namespace p1;

const char* const p1::kProgram = "budgets";

namespace {

constexpr u32 kMaxThreads = 16, kSharers = 2;
constexpr u64 kStack = 2 * kPage, kMs = 1'000'000;
constexpr u64 kBudget = 10 * kMs, kPeriod = 50 * kMs, kPeriods = 40;

alignas(16) u8 g_stack[kMaxThreads][kStack];
u32 g_stop, g_running, g_never;

u64 now_ns()
{
	return now() * 1'000 / (g_support->timebase_hz / 1'000'000);
}
void pause(u64 ns)
{
	const u64 end = now_ns() + ns;
	while (now_ns() < end) {
		(void)addr_wait(&g_never, 0, end);
	}
}

[[noreturn]] void spin()
{
	__atomic_fetch_add(&g_running, 1, __ATOMIC_RELAXED);
	while (__atomic_load_n(&g_stop, __ATOMIC_RELAXED) == 0) {
	}
	exit(0);
}
kaos_handle_t context(u32 priority, u64 budget, u64 period)
{
	const kaos_sysret x =
	    call(KAOS_SYS_SCHED_CREATE, KAOS_SCHED_FIXED, priority, 0, budget, period);
	if (x.status != KAOS_OK) {
		give_up("no context");
	}
	return x.r1;
}
kaos_handle_t spinner(u32 i, kaos_handle_t sched)
{
	kaos_thread_args args{};
	args.sched = sched;
	args.pc = reinterpret_cast<u64>(&spin);
	args.sp = reinterpret_cast<u64>(g_stack[i] + kStack);
	const kaos_sysret t =
	    call(KAOS_SYS_THREAD_CREATE, g_start->domain, reinterpret_cast<u64>(&args));
	if (t.status != KAOS_OK || call(KAOS_SYS_THREAD_START, t.r1).status != KAOS_OK) {
		give_up("no thread");
	}
	return t.r1;
}
kaos_thread_info info(kaos_handle_t thread)
{
	kaos_thread_info t{};
	check(call(KAOS_SYS_THREAD_INFO, thread, reinterpret_cast<u64>(&t)).status == KAOS_OK,
	      "thread_info");
	return t;
}
void stop(const kaos_handle_t* threads, u32 n)
{
	__atomic_store_n(&g_stop, 1, __ATOMIC_RELAXED);
	for (u32 i = 0; i < n; i++) {
		while (info(threads[i]).state != KAOS_THREAD_EXITED) {
			pause(kMs); // it needs a core, which one that yields up here would keep
		}
		close(threads[i]);
	}
	g_stop = g_running = 0;
}
u64 cpu_time(const kaos_handle_t* threads, u32 n)
{
	u64 sum = 0;
	for (u32 i = 0; i < n; i++) {
		sum += info(threads[i]).cpu_time_ns;
	}
	return sum;
}

// What the sharers of one budget got, in 1/1000 of the time.
u64 share()
{
	const kaos_handle_t x = context(100, kBudget, kPeriod);
	kaos_handle_t t[kSharers];
	for (u32 i = 0; i < kSharers; i++) {
		t[i] = spinner(i, x);
	}
	pause(kPeriod);
	const u64 t0 = now_ns(), c0 = cpu_time(t, kSharers);
	pause(kPeriods * kPeriod);
	const u64 ran = cpu_time(t, kSharers) - c0, took = now_ns() - t0;
	stop(t, kSharers);
	close(x);
	// A period may be cut at either end; and a slice's end is as late as the machine under this one
	// makes the timer.
	check(ran <= (took / kPeriod + 2) * kBudget * 5 / 4, "more than the budget");
	check(ran >= (took / kPeriod - 2) * kBudget / 2, "less than half of the budget");
	return ran * 1000 / took;
}

// The ns from a domain's kill to its reap, beside two spinners for every core.
u64 reap(kaos_handle_t hogs)
{
	const u32 n = 2 * g_support->cores_online;
	check(n <= kMaxThreads, "too many cores");
	kaos_handle_t t[kMaxThreads];
	for (u32 i = 0; i < n; i++) {
		t[i] = spinner(i, hogs);
	}
	const u64 limit = now_ns() + 5'000 * kMs;
	while (__atomic_load_n(&g_running, __ATOMIC_RELAXED) != n && now_ns() < limit) {
		pause(kMs);
	}
	check(g_running == n, "a spinner that never ran");
	const kaos_sysret d = call(KAOS_SYS_DOMAIN_CREATE);
	check(d.status == KAOS_OK, "domain_create");
	const u64 t0 = now_ns();
	check(call(KAOS_SYS_DOMAIN_KILL, d.r1, 1).status == KAOS_OK, "domain_kill");
	kaos_domain_info i{};
	while (i.state != KAOS_DOMAIN_DEAD && now_ns() < t0 + 1'000 * kMs) {
		pause(kMs);
		check(call(KAOS_SYS_DOMAIN_INFO, d.r1, reinterpret_cast<u64>(&i)).status == KAOS_OK,
		      "domain_info");
	}
	const u64 took = now_ns() - t0;
	check(i.state == KAOS_DOMAIN_DEAD, "real-time threads kept a domain from its reap");
	stop(t, n);
	close(d.r1);
	return took;
}

} // namespace

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 /*others*/)
{
	g_start = start;
	g_support = support;
	// Above the spinners. No work of its own waits for them.
	const kaos_handle_t mine = context(210, 0, 0), hogs = context(200, 0, 0);
	check(call(KAOS_SYS_SCHED, KAOS_SCHED_OP_BIND, start->thread, mine).status == KAOS_OK, "bind");
	yield();
	const u64 got = share();
	const u64 us = reap(hogs) / 1'000;
	Line() << "budgets: share=" << got << "/1000 reaped_us=" << us
	       << " selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	exit(g_bad);
}
