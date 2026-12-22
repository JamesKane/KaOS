// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Interrupts on RV64 (LLD-01.4): the PLIC driver, IPIs through SBI, and the kernel's binding of
// core::intc::Intc. S-mode never takes an interrupt (sstatus.SIE = 0): intc_dispatch runs at a
// trap from U-mode and in the idle loop. On an AIA machine the lines wait for M9.aia; its IPIs go
// through SBI too, which every firmware offers.
#pragma once

#include "layout.hpp"

#include <intc/intc.hpp>

namespace kaos::boot {
struct BootFacts;
}

namespace kaos::crucible {

using core::intc::IpiKind;

inline constexpr u64 SIP_SSIP = u64(1) << 1, SIP_STIP = u64(1) << 5, SIP_SEIP = u64(1) << 9;

inline u64 read_sip()
{
	u64 v;
	asm volatile("csrr %0, sip" : "=r"(v));
	return v;
}

// Step 12, on core 0 before the upper half is sealed: maps the PLIC, masks every source
// and completes what firmware left in flight.
void intc_init(const boot::BootFacts& f, bool svpbmt);
// On each hart, once it runs: its context opened with nothing enabled, and SSIE and SEIE on (the
// timer's STIE is timer_init's).
void intc_init_core(const boot::BootFacts& f, u32 hart);

// Everything pending in `sip` but the timer (LLD-02.5's): IPIs first, then lines.
void intc_dispatch(u64 sip);

void send_ipi(u64 cores, IpiKind k); // to started cores; panics if the firmware refuses
// A panic's first act: every other core stops for good, or has had 1 ms to.
void stop_others();
[[noreturn]] void stop_this_core();

// A spinning core takes no interrupt: it looks for another core's Stop itself.
void poll_stop();
// `pause` (Zihintpause); a hint, so nothing on a hart without it.
inline void cpu_relax()
{
	asm volatile(".word 0x0100000f");
}

// The debug kernel's self-test, with every core up: ipi_all_pairs, and the console UART's line
// delivered on each core in turn (LLD-01.4 §8).
#if KAOS_DEBUG
void intc_selftest(const boot::BootFacts& f);
#else
inline void intc_selftest(const boot::BootFacts&)
{
}
#endif

} // namespace kaos::crucible
