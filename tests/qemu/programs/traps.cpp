// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Hardware traps on the machine's own firmware (LLD-02.6 §4.11): UTC, set and read back through the
// support page, and at the end the machine turned off.
#include "p1.hpp"

#include <kaos/abi/rights.h>

using namespace p1;

const char* const p1::kProgram = "traps";

namespace {

kaos_sysret op(u64 what, u64 h = 0, u64 a2 = 0, u64 a3 = 0, u64 a4 = 0)
{
	return call(KAOS_SYS_LEASE, what, h, a2, a3, a4);
}
kaos_sysret fn(kaos_handle_t trap, u64 f, u64 a = 0, u64 b = 0)
{
	return op(KAOS_LEASE_OP_TRAP_CALL, trap, f, a, b);
}

} // namespace

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64)
{
	g_start = start;
	g_support = support;
	const kaos_handle_t l = op(KAOS_LEASE_OP_ROOT).r1;
	const kaos_handle_t all = op(KAOS_LEASE_OP_TRAP, l, 0x3F).r1;
	const kaos_handle_t clock = op(KAOS_LEASE_OP_TRAP, l, 1 << KAOS_TRAP_FN_CLOCK_SET).r1;
	check(all != 0 && clock != 0, "the traps");
	check(kaos_support_utc(support).seconds == 0, "UTC before anybody set it");
	for (u64 i = 1; i <= 1000; i++) {
		const u64 before = now();
		check(fn(clock, KAOS_TRAP_FN_CLOCK_SET, 1000 + i, i).status == KAOS_OK, "CLOCK_SET");
		const kaos_utc u = kaos_support_utc(support);
		check(u.seconds == 1000 + i && u.nanoseconds == i && u.ticks_at >= before &&
		          u.ticks_at <= now(),
		      "UTC as it was set");
	}
	check(fn(all, KAOS_TRAP_FN_PROBE, KAOS_TRAP_FN_SYSTEM_OFF).r1 == 1, "QEMU can be turned off");
	check(fn(all, KAOS_TRAP_FN_PROBE, KAOS_TRAP_FN_WARM_BOOT).r1 == 0, "there is no warm boot");
	check(fn(clock, KAOS_TRAP_FN_SYSTEM_OFF).status == KAOS_NO_RIGHTS, "off without the right");
	Line() << "traps: selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	Line() << "KAOS DONE status=" << u64{g_bad};
	(void)fn(all, KAOS_TRAP_FN_SYSTEM_OFF);
	give_up("the machine is still on");
}
