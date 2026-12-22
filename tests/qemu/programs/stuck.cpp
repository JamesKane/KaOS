// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Two threads that call each other's endpoint and never receive (LLD-02.7 §8). The first thread
// sleeps past the report, then ends them: the report has not touched them.
#include "p1.hpp"

#include <kaos/abi/ipc.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>

using namespace p1;

const char* const p1::kProgram = "stuck";

namespace {

constexpr u64 kStack = 2 * kPage, kSecond = 1'000'000'000;
alignas(16) u8 g_stacks[2][kStack];
kaos_handle_t g_endpoint[2];

[[noreturn]] void caller(u64 me)
{
	(void)call_short(KAOS_SYS_IPC_CALL, g_endpoint[1 - me]);
	exit(1); // nobody answers
}

kaos_handle_t thread(u32 n, const char* name, u64 name_length)
{
	kaos_thread_args a{};
	a.sched = g_start->sched;
	a.pc = reinterpret_cast<u64>(caller);
	a.sp = reinterpret_cast<u64>(g_stacks[n] + kStack);
	a.arg0 = n;
	const kaos_sysret r = call(KAOS_SYS_THREAD_CREATE, g_start->domain, reinterpret_cast<u64>(&a));
	check(r.status == KAOS_OK, "thread_create");
	check(call(KAOS_SYS_THREAD_CTL, KAOS_THREAD_OP_SET_NAME, r.r1, reinterpret_cast<u64>(name),
	           name_length)
	              .status == KAOS_OK,
	      "a thread's name");
	check(call(KAOS_SYS_THREAD_START, r.r1).status == KAOS_OK, "thread_start");
	return r.r1;
}

} // namespace

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64)
{
	g_start = start;
	g_support = support;
	for (kaos_handle_t& e : g_endpoint) {
		const kaos_sysret r = call(KAOS_SYS_ENDPOINT_CREATE);
		check(r.status == KAOS_OK, "endpoint_create");
		e = r.r1;
	}
	const kaos_handle_t t[2] = {thread(0, "left", 4), thread(1, "right", 5)};
	Line() << "stuck: two threads call each other";
	const kaos_sysret s = call(KAOS_SYS_SIGNAL_CREATE);
	check(call(KAOS_SYS_SIGNAL_WAIT, s.r1, 1, 4 * kSecond).status == KAOS_TIMED_OUT,
	      "a wait of 4 s from boot");
	for (const kaos_handle_t h : t) {
		check(call(KAOS_SYS_THREAD_CTL, KAOS_THREAD_OP_KILL, h, u64(-1)).status == KAOS_OK,
		      "a kill");
		check(wait(h) == -1, "a killed thread's code");
	}
	Line() << "stuck: selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	exit(g_bad);
}
