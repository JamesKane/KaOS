// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// start.S's part for P1's programs on the host (LLD-12.2 §8, `h3.calls`): what a host program can
// do of it.
#include "p1.hpp"

using p1::u32;
using p1::u64;

extern "C" {

void kaos_host_main(u64 a0, u64 a1)
{
	p1_main(reinterpret_cast<const kaos_start_info*>(a0),
	        reinterpret_cast<const kaos_support_page*>(a1), 0);
}

// Thread bodies: they are declared without the argument that the thread has, as in start.S.
[[gnu::used]] static void load_at(u64 a0)
{
	(void)*reinterpret_cast<volatile const u64*>(a0);
	p1::exit(1);
}
[[gnu::naked]] void try_load()
{
	__asm__("jmp %P0" : : "X"(load_at));
}

// The registers of a call are RV64's own test; here only its answer counts.
void call_with_regs(CallRegs* r)
{
	const kaos_sysret s =
	    kaos_syscall_short(r->x[17], r->x[10], r->x[11], r->x[12], r->x[13], r->x[14]);
	for (u32 n = 0; n < 32; n++) {
		r->x[n] = 0x100 + n;
		r->f[n] = 0x200 + n;
	}
	const u64 answer[5] = {s.status, s.r1, s.r2, s.r3, s.r4};
	for (u32 i = 0; i < 5; i++) {
		r->x[10 + i] = answer[i];
	}
}
}
