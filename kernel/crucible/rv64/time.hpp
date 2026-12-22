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

// This core's clock, in its record at CORE_CLOCK. timer_init makes it.
KernelClock& core_clock();

// Core 0, once: how every hart's compare is written: Sstc if the harts have it, else SBI TIME,
// else the legacy set_timer.
void timer_choose(bool sstc);
// On each hart: the core's clock from the devicetree's timebase, the compare disarmed, STIE on.
void timer_init(u64 timebase_hz);
bool timer_sstc();
const char* timer_kind();

} // namespace kaos::crucible
