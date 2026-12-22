// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// See p1.hpp.
#include "p1.hpp"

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
	kaos_thread_args args{};
	args.sched = g_start->sched;
	args.pc = reinterpret_cast<u64>(body);
	args.arg0 = a0;
	const kaos_sysret t =
	    call(KAOS_SYS_THREAD_CREATE, g_start->domain, reinterpret_cast<u64>(&args));
	const bool ok = t.status == KAOS_OK && call(KAOS_SYS_THREAD_START, t.r1).status == KAOS_OK;
	const std::int64_t code = ok ? wait(t.r1) : 0;
	check(code == 1 || code == -1, "a thread");
	close(t.r1);
	return code == 1;
}

} // namespace p1
