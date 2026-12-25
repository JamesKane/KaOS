// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a child tells its parent (LLD-10.3 §3.2). The parent makes the page and fills it in before
// the child runs; from then on the child writes it, and the parent, who reads it, trusts nothing
// in it: a wrong value harms only the child.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace kaos::root {

struct TeamPage {
	uint32_t magic, version;
	uint32_t listening;    // 1 when the signal thread waits
	uint32_t stop_request; // a signal that asks to be stopped (P2.shell)
	uint64_t caught;       // signals with a handler
	uint64_t ignored;      // and in the upper half those that every thread blocks (outside.hpp)
	uint64_t cpu_time_ns;  // these three by _exit
	uint64_t children_cpu_ns;
	uint64_t peak_frames;
	uint64_t reserved;
};
inline constexpr uint32_t kTeamPageMagic = 0x4750'544B; // "KTPG"

static_assert(sizeof(TeamPage) == 64);
static_assert(offsetof(TeamPage, listening) == 8 && offsetof(TeamPage, stop_request) == 12);
static_assert(offsetof(TeamPage, caught) == 16 && offsetof(TeamPage, ignored) == 24);
static_assert(offsetof(TeamPage, cpu_time_ns) == 32 && offsetof(TeamPage, children_cpu_ns) == 40);
static_assert(offsetof(TeamPage, peak_frames) == 48 && offsetof(TeamPage, reserved) == 56);

} // namespace kaos::root
