// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The first program (LLD-02.1 §4.8, LLD-01.7 §4.9): its domain, segments, stack, start handles
// and thread.
#pragma once

#include <cstdint>

namespace kaos::boot {
struct BootFacts;
class Report;
} // namespace kaos::boot

namespace kaos::core::object {
struct DomainSlot;
}

namespace kaos::crucible {

// On core 0 before it schedules, once every core is up; freezes the report. Without a program
// this does nothing. `log_pa`: the system log's pages.
void first_program_prepare(const boot::BootFacts& f, boot::Report& report, std::uint64_t log_pa);
// Starts the thread. With no image, no program or a bad one: a panic. A debug kernel that was
// given no image says so and goes on: its self-tests needed none.
void first_program_start();
// Each domain's end comes by here. The first program's is a panic, INIT_ENDED: nothing would start
// or restart anything any more (LLD-03.2 §4.1).
void first_program_reaped(const core::object::DomainSlot& d);

} // namespace kaos::crucible
