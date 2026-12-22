// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The program that `spawn` loads: checks what it was started with, that its writable memory is
// its own while others of the same file run, and that it cannot give away what it has not got. It
// closes its handles, since they hold its own domain, and exits with its number.
#include "loader.hpp"

#include <kaos/abi/kinds.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>
#include <kaos/abi/version.h>

using namespace p1;

const char* const p1::kProgram = "child";

__asm__(".section .rodata.big,\"a\"\n.balign 4096\nbig:\n.rept 64\n.fill 512, 8, 0x5a\n.endr\n"
        ".previous\n"); // more than all the frames a child costs its maker
extern "C" const u64 big[];

namespace {

constexpr u64 kBigPages = 64;

u64 g_data = 0x0123'4567'89AB'CDEF; // in the file
u64 g_bss[2 * kPage / 8];           // not

u32 authorities(kaos_handle_t domain)
{
	kaos_domain_info d{};
	check(call(KAOS_SYS_DOMAIN_INFO, domain, reinterpret_cast<u64>(&d)).status == KAOS_OK &&
	          d.live_threads == (domain == g_start->domain ? 1 : 0),
	      "a domain");
	return d.authorities;
}

void check_start(u64 others)
{
	const kaos_start_info& s = *g_start;
	check(others == 0, "a register is not zero");
	check(s.magic == KAOS_START_MAGIC && s.abi_version == KAOS_ABI_VERSION && s.bootfs == 0,
	      "the start page");
	check(g_support->magic == KAOS_SUPPORT_MAGIC, "the support page");
	handle(s.domain, KAOS_KIND_DOMAIN, u32{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_KILL, "domain");
	handle(s.thread, KAOS_KIND_THREAD, u32{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_START, "thread");
	handle(s.sched, KAOS_KIND_SCHED_CONTEXT,
	       u32{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_BIND | KAOS_RIGHT_CONFIGURE, "sched");
	check(authorities(s.domain) == KAOS_AUTH_LOG, "the authorities");
	const u64 here = reinterpret_cast<u64>(__builtin_frame_address(0));
	check(here > s.stack_base && here < s.stack_base + s.stack_size, "the stack");
	auto* msg = reinterpret_cast<volatile u64*>(s.msg_page); // before a fault's message is in it
	check(*msg == 0, "the message page");
	*msg = 7;
	check(!survives(try_load, s.stack_base - 8), "no gap below the stack");
	check(!survives(try_store, reinterpret_cast<u64>(g_start)), "the start page is writable");
	check(!survives(try_store, reinterpret_cast<u64>(&leaf)), "the text is writable");
	check(!survives(try_store, reinterpret_cast<u64>(big)), "the constants are writable");
}

void check_memory(u64 me)
{
	check(g_data == 0x0123'4567'89AB'CDEF, "the data segment");
	u64 sum = 0;
	for (const u64 v : g_bss) {
		sum |= v;
	}
	check(sum == 0, "the zeroed segment");
	for (u64 i = 0; i < kBigPages; i++) {
		check(big[i * kPage / 8] == 0x5a, "the constants");
	}
	// The others of this file do the same at the same address.
	for (u32 i = 0; i < 50; i++) {
		__atomic_store_n(&g_data, me + i, __ATOMIC_RELAXED);
		g_bss[kPage / 8] = me + i;
		yield();
		check(__atomic_load_n(&g_data, __ATOMIC_RELAXED) == me + i && g_bss[kPage / 8] == me + i,
		      "another's data");
	}
}

} // namespace

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 others)
{
	g_start = start;
	g_support = support;
	const u64 me = child_words()[0];
	if (me == 0) { // nothing to do but be killed
		for (;;) {
			yield();
		}
	}
	check_start(others);
	check_memory(me);
	// It has LOG only, so its own child has that at most.
	const kaos_sysret d =
	    call(KAOS_SYS_DOMAIN_CREATE, u32{KAOS_AUTH_MINT_EXEC} | KAOS_AUTH_REALTIME);
	check(d.status == KAOS_OK && authorities(d.r1) == 0, "authorities it has not got");
	close(d.r1);
	for (const kaos_handle_t h : {start->sched, start->thread, start->domain}) {
		close(h);
	}
	exit(g_bad != 0 ? 1 : me);
}
