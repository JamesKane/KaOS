// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The harts (LLD-01.1 §3.3, §3.5, §4.6 steps 9 and 14, §4.7): each core's area and record, the
// probes every hart runs on itself, and the secondaries' start through SBI HSM.
#pragma once

#include "boot.hpp"
#include "core_offsets.hpp"
#include "layout.hpp"

#include <crucible/barrier.hpp>

namespace kaos::boot {
struct BootFacts;
class Report;
} // namespace kaos::boot

namespace kaos::crucible {

// §3.3: core i's record. Core 0's is g_core0 in the image; the others' are mapped by percore_init.
inline Core& core_record(u32 i)
{
	uptr at =
	    i == 0 ? reinterpret_cast<uptr>(&g_core0) : layout::percore(i) + layout::PERCORE_RECORD;
	asm("" : "+r"(at)); // mapped by percore_init: not a fixed address to the analyzer
	return *reinterpret_cast<Core*>(at);
}
inline Core& this_core()
{
	Core* c;
	asm("mv %0, tp" : "=r"(c));
	return *c;
}

// Step 9: stacks, emergency stacks and records for cores 0 to cores - 1, each record's identity
// and stack words set. Core 0's words move to its own area; its caller then switches stacks.
void percore_init(const boot::BootFacts& f);

// What a hart finds out about itself (LLD-01.6 §4.9). Every core must find what core 0 found.
struct HartProbe {
	u64 vlenb = 0; // 0 without V
	u32 asid_bits = 0;
	bool sstc = false;
	CacheFacts cache;
};
inline constexpr u32 MismatchVlenb = 1, MismatchAsid = 2, MismatchCache = 4, MismatchSstc = 8;
u32 compare_probes(const HartProbe& core0, const HartProbe& mine);

// Runs the probes on this hart, facts.harts[hart]; also sets its senvcfg. After trap_init.
HartProbe hart_probe(const boot::BootFacts& f, u32 hart);

// Step 14: starts the secondaries one at a time and prints the `KaOS harts:` line. Harts that
// fail, never arrive or differ from core 0 are reported and left out.
void harts_start(const boot::BootFacts& f, const HartProbe& core0, u64 load_pa, u64 image_size,
                 boot::Report& report);

u64 started_cores(); // bit i: core i is up

#if KAOS_DEBUG
// Until the scheduler (M5.sched): runs `fn(core)` on every started core at once, core 0 being
// the caller; returns their number when all are done. A kick wakes the idle ones.
u32 on_each_core(void (*fn)(u32 core));
void idle_work(u32 core); // the secondaries' part of it, from the idle loop
#else
inline void idle_work(u32)
{
}
#endif

// The words of a start block (§3.5).
enum StartStatus : u64 {
	StartNone = 0,
	StartArrived = START_ARRIVED,
	StartUp = 2,
	StartBad = 0xBAD
};
enum StartClaim : u32 { ClaimNone = 0, ClaimJoined = 1, ClaimAbandoned = 2 };

} // namespace kaos::crucible

extern "C" {
extern kaos::crucible::SecondaryStart g_start_blocks[kaos::crucible::layout::MAX_CORES];
void _secondary_start();
[[noreturn]] void secondary_main(kaos::crucible::u64 hartid, kaos::crucible::Core* core);
}
