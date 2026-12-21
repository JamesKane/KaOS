// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The RV64 timer (LLD-01.2 §4.5, LLD-01.4 §4.1, LLD-02.5 §4.5): `rdtime`, and one compare per
// hart, `stimecmp` with Sstc or SBI `set_timer` without it. The kernel never takes the interrupt
// in S-mode: STIE is set so U-mode traps on it and `wfi` wakes on it.
#pragma once

#include "layout.hpp"

#include <time/clock.hpp>

namespace kaos::crucible {

inline u64 time_now()
{
	u64 t = 0;
	asm volatile("rdtime %0" : "=r"(t));
	return t;
}

// Absolute ticks; core::time::kNever disarms (and lowers STIP).
void timer_arm(u64 ticks);

struct KernelTimePlatform {
	u64 time_now() { return crucible::time_now(); }
	void timer_arm(u64 ticks) { crucible::timer_arm(ticks); }
};
using KernelClock = core::time::CoreClock<KernelTimePlatform>;

// Core 0's clock until the per-core records exist (M3.harts).
KernelClock& core0_clock();

// Boot: the clock from the devicetree's timebase, the compare through Sstc if the hart has it
// (else SBI TIME, else the legacy set_timer), disarmed, and STIE on.
void timer_init(u64 timebase_hz, bool sstc);
bool timer_sstc();
const char* timer_kind();

} // namespace kaos::crucible
