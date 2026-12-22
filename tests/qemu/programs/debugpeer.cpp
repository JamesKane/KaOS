// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Those whom debug.cpp debugs.
#include "debug.hpp"
#include "loader.hpp"

#include <kaos/abi/structs.h>

using namespace p1;

const char* const p1::kProgram = "debugpeer";

namespace {

constexpr u64 kStack = 2 * kPage;

alignas(kPage) u8 g_stacks[kWorkers > kHung ? kWorkers : kHung][kStack];
alignas(64) State g_state;
kaos_handle_t g_service;
u32 g_ready;

u64 load(const u64& w)
{
	return __atomic_load_n(&w, __ATOMIC_ACQUIRE);
}
kaos_sysret tell(DebugTag tag, u64 word)
{
	*reinterpret_cast<volatile u64*>(g_start->msg_page) = word;
	const kaos_sysret r = call_short(KAOS_SYS_IPC_CALL, g_service, tag, kaos_meta(1, 0));
	check(r.status == KAOS_OK, "the service's answer");
	return r;
}
kaos_handle_t spawn(void (*body)(u64), u32 i)
{
	kaos_thread_args args{};
	args.sched = g_start->sched;
	args.pc = reinterpret_cast<u64>(body);
	args.sp = reinterpret_cast<u64>(g_stacks[i] + kStack);
	args.arg0 = i;
	const kaos_sysret t =
	    call(KAOS_SYS_THREAD_CREATE, g_start->domain, reinterpret_cast<u64>(&args));
	if (t.status != KAOS_OK || call(KAOS_SYS_THREAD_START, t.r1).status != KAOS_OK) {
		give_up("no thread");
	}
	return t.r1;
}

[[noreturn]] void hung(u64 /*i*/)
{
	(void)call_short(KAOS_SYS_IPC_CALL, g_service, kEcho);
	give_up("somebody answered");
}

// The instructions that the debugger steps over: what a0, or s2, is after them.
u64 breakpoint()
{
	register u64 a0 __asm__("a0") = 0;
	__asm__ volatile(".option push\n.option norvc\nebreak\n.option pop" : "+r"(a0));
	return a0;
}
u64 illegal()
{
	register u64 s2 __asm__("s2") = 1;
	__asm__ volatile(".4byte 0xC0001073" : "+r"(s2)); // a write of the cycle counter
	return s2;
}
[[noreturn]] void faulter()
{
	auto* const hole = reinterpret_cast<volatile u64*>(kHole);
	check(hole[1] == kFilled, "a page that the debugger brought");
	hole[2] = 1;
	check(hole[2] == 1, "a store after a RESUME");
	check(breakpoint() == kSkipped, "RESUME_AT");
	check(illegal() == kEdited, "registers written in a fault");
	(void)tell(kSlept, g_bad);
	hole[kPage / 8] = 1;
	give_up("the domain lives");
}

[[noreturn]] void worker(u64 i)
{
	u64& n = g_state.count[i];
	__atomic_fetch_add(&g_ready, 1, __ATOMIC_RELEASE);
	while (load(g_state.over) == 0) {
		if (i % 2 != 0) {
			const u64 tag = kEcho + (i << 32 | n);
			const kaos_sysret r = call_short(KAOS_SYS_IPC_CALL, g_service, tag);
			if (r.status != KAOS_OK || r.r1 != tag + 1) {
				exit(1); // a call that was made twice, or not
			}
		}
		__atomic_store_n(&n, n + 1, __ATOMIC_RELEASE);
	}
	exit(0);
}

} // namespace

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 /*others*/)
{
	g_start = start;
	g_support = support;
	g_service = child_words()[kService];
	const Part part = Part(child_words()[kPart]);
	if (part == Part::Lone) {
		*reinterpret_cast<volatile u64*>(kHole) = 1;
		give_up("the domain lives");
	}
	if (part == Part::Faulter) {
		faulter();
	}
	kaos_handle_t t[kWorkers]{};
	if (part == Part::Storm) {
		for (u32 i = 0; i < kWorkers; i++) {
			t[i] = spawn(worker, i);
		}
		while (__atomic_load_n(&g_ready, __ATOMIC_ACQUIRE) != kWorkers) {
			yield();
		}
	}
	(void)tell(kHello, reinterpret_cast<u64>(&g_state));
	switch (part) {
	case Part::Hung:
		for (u32 i = 0; i < kHung; i++) {
			(void)spawn(hung, i);
		}
		hung(0);
	case Part::Sleeper:
		(void)tell(kSlept, call(KAOS_SYS_ADDR_WAIT, reinterpret_cast<u64>(&g_state.word)).status);
		break;
	default:
		for (const kaos_handle_t h : t) {
			check(wait(h) == 0, "a worker's call");
		}
		(void)tell(kSlept, g_state.count[1] + g_state.count[3]);
		break;
	}
	exit(g_bad);
}
