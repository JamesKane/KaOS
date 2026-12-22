// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// See p1.hpp.
#include "p1.hpp"

#include <kaos/abi/ipc.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>

extern "C" {
p1::u64 __stack_chk_guard = 0x5ca1ab1e5ca1ab1e;
[[noreturn]] void __stack_chk_fail()
{
	p1::give_up("stack smashed");
}
}

namespace p1 {

static_assert(KAOS_SYS_THREAD_EXIT == 12); // start.S

const kaos_start_info* g_start;
const kaos_support_page* g_support;
u32 g_bad;

void check(bool ok, const char* what)
{
	if (!ok) {
		g_bad++;
		Line() << kProgram << ": wrong: " << what;
	}
}
void give_up(const char* what)
{
	Line() << kProgram << ": " << what << " selftest=FAIL";
	exit(1);
}

u64 map(kaos_handle_t memory, u64 first, u64 pages, u32 prot)
{
	// The first gap from here. Without a hint each mapping would go after the last, and the tables
	// of what is unmapped stay until the space ends (LLD-01.5 Q-LLD-01.5.2).
	constexpr u64 kFrom = 0x1000'0000;
	const kaos_sysret r = call(KAOS_SYS_VM_MAP, g_start->domain, memory, first, pages, kFrom, prot);
	return r.status == KAOS_OK ? r.r1 : 0;
}
void unmap(u64 va, u64 pages)
{
	check(call(KAOS_SYS_VM_UNMAP, g_start->domain, va, pages).status == KAOS_OK, "vm_unmap");
}
void close(kaos_handle_t h)
{
	check(call(KAOS_SYS_CAP_CLOSE, h).status == KAOS_OK, "cap_close");
}

u64 handle(kaos_handle_t h, u32 kind, u32 rights, const char* what)
{
	kaos_cap_info i{};
	const bool ok = call(KAOS_SYS_CAP_INFO, h, reinterpret_cast<u64>(&i)).status == KAOS_OK;
	check(ok && i.kind == kind && i.rights == rights, what);
	return i.aux0;
}
u64 frames_used()
{
	kaos_domain_info d{};
	check(call(KAOS_SYS_DOMAIN_INFO, g_start->domain, reinterpret_cast<u64>(&d)).status == KAOS_OK,
	      "domain_info");
	return d.frames_used;
}
void yield()
{
	(void)call(KAOS_SYS_SCHED, KAOS_SCHED_OP_YIELD);
}
u64 now()
{
	u64 t = 0;
	__asm__ volatile("rdtime %0" : "=r"(t));
	return t;
}

u32 core_of(kaos_handle_t thread)
{
	kaos_thread_info info{};
	if (call(KAOS_SYS_THREAD_INFO, thread, reinterpret_cast<u64>(&info)).status != KAOS_OK) {
		give_up("thread_info");
	}
	return info.last_core;
}
u32 spread(u32 me, u32 threads, kaos_handle_t self)
{
	static u32 turn, word;
	static u64 taken; // a bit for each core that has its thread
	constexpr u32 kSpins = 1 << 16;
	for (u32 n = 1; __atomic_load_n(&turn, __ATOMIC_ACQUIRE) != me; n++) {
		if (n % kSpins == 0) {
			yield(); // the one whose turn it is may be on this core
		}
	}
	u32 core = core_of(self);
	for (u32 tries = 0; (taken >> core & 1) != 0 && tries < 1000; tries++) {
		const u64 at = kaos_ticks_to_ns(g_support, now()) + 100'000;
		(void)call(KAOS_SYS_ADDR_WAIT, reinterpret_cast<u64>(&word), 0, at);
		core = core_of(self);
	}
	taken |= u64{1} << core;
	__atomic_store_n(&turn, me + 1, __ATOMIC_RELEASE);
	for (u32 n = 1; __atomic_load_n(&turn, __ATOMIC_ACQUIRE) < threads; n++) {
		if (n % kSpins == 0) {
			yield();
		}
	}
	return core;
}

std::int64_t wait(kaos_handle_t thread)
{
	kaos_thread_info info{};
	while (call(KAOS_SYS_THREAD_INFO, thread, reinterpret_cast<u64>(&info)).status == KAOS_OK) {
		if (info.state == KAOS_THREAD_EXITED) {
			return info.exit_code;
		}
		yield();
	}
	check(false, "thread_info");
	return 0;
}
bool survives(void (*body)(), u64 a0)
{
	// Its fault, if it has one, comes here, and ends it alone.
	const kaos_handle_t faults = call(KAOS_SYS_ENDPOINT_CREATE).r1;
	check(call(KAOS_SYS_FAULT_BIND, g_start->domain, faults).status == KAOS_OK, "fault_bind");
	kaos_thread_args args{};
	args.sched = g_start->sched;
	args.pc = reinterpret_cast<u64>(body);
	args.arg0 = a0;
	const kaos_sysret t =
	    call(KAOS_SYS_THREAD_CREATE, g_start->domain, reinterpret_cast<u64>(&args));
	const bool ok = t.status == KAOS_OK && call(KAOS_SYS_THREAD_START, t.r1).status == KAOS_OK;
	std::int64_t code = 0;
	for (kaos_thread_info info{}; ok && info.state != KAOS_THREAD_EXITED; yield()) {
		const kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, faults, 1);
		if (r.status == KAOS_OK) {
			*reinterpret_cast<volatile u64*>(g_start->msg_page) = u64(-1);
			check(
			    call(KAOS_SYS_IPC_REPLY, r.r4, KAOS_VERDICT_KILL_THREAD, kaos_meta(1, 0)).status ==
			        KAOS_OK,
			    "a verdict");
		}
		if (call(KAOS_SYS_THREAD_INFO, t.r1, reinterpret_cast<u64>(&info)).status != KAOS_OK) {
			break;
		}
		code = info.exit_code;
	}
	check(code == 1 || code == -1, "a thread");
	close(t.r1);
	check(call(KAOS_SYS_FAULT_BIND, g_start->domain, 0).status == KAOS_OK, "fault_bind of nothing");
	close(faults);
	return code == 1;
}

} // namespace p1
