// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A panic, the record it leaves for the next boot, and the stuck report (LLD-02.7 §4.7-§4.9).
#pragma once

#include "frame.hpp"
#include "layout.hpp"

#include <debug/panic_record.hpp>

namespace kaos::boot {
struct BootFacts;
struct Options;
class Report;
} // namespace kaos::boot

namespace kaos::crucible {

using core::debug::PanicReason;
using core::debug::PanicTrap;

// The other cores stop, the message goes to the console, the log and the record, and the machine
// resets, stops or is turned off (§4.8). `trap`: zeros where no trap brought it here. `regs`: the
// frame to print, or null. Any core, any time, on any stack, with any lock held: it takes none.
[[noreturn, gnu::format(printf, 4, 5)]]
void panic(PanicReason reason, const PanicTrap& trap, const rv64::Frame* regs, const char* fmt,
           ...);

void panic_options(const boot::BootFacts& f); // kaos.panic.reset; before this: turned off
void panic_booted();                          // the first program is next: kpanic is INVARIANT now

// After the console and this hart's cache facts, before the upper half is sealed: maps the
// record's page, prints and clears what the last boot left there, and reports it.
void panic_record_boot_check(const boot::BootFacts& f, boot::Report& report);

#if KAOS_DEBUG
// kaos.test.panic=once: a kernel trap, unless the last boot left a record; with kaos.test.spoil=1
// the record is spoilt.
void panic_selftest(const boot::BootFacts& f);
#else
inline void panic_selftest(const boot::BootFacts&)
{
}
#endif

// §4.7: `seconds` from now, once, on this core (core 0); 0: never.
void stuck_report_arm(u32 seconds);
void stuck_report();

} // namespace kaos::crucible
