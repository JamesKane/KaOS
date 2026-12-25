// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// From a BeOS priority to the kernel's scheduling context and back (LLD-03.6 §3.1). Nobody else
// writes the formula.
#pragma once

#include <kaos/abi/calls.h>
#include <kaos/abi/structs.h>
#include <stdint.h>

namespace kaos::priority {

inline constexpr int kLowest = 0, kNormal = 10, kSharedMost = 19, kFirstFixed = 20, kMostFixed = 99,
                     kFirstRealTime = 100, kHighest = 120;
inline constexpr uint8_t kSystemBand = 160; // the kernel's numbers from here to 191 are not BeOS's

constexpr int clamp(int be)
{
	return be < kLowest ? kLowest : be > kHighest ? kHighest : be;
}

constexpr uint8_t of(int be)
{
	const int p = clamp(be);
	return static_cast<uint8_t>(p == 0               ? 0
	                            : p <= kSharedMost   ? 1 + 4 * (p - 1)
	                            : p < kFirstRealTime ? 80 + (p - kFirstFixed)
	                                                 : 192 + 3 * (p - kFirstRealTime));
}

// The largest one whose number is not above the kernel's.
constexpr int back(uint8_t kernel)
{
	int be = kLowest;
	while (be < kHighest && of(be + 1) <= kernel) {
		be++;
	}
	return be;
}

// A context for it. Below 20 there is no budget, and the threads of a team share one for each
// level; from 20 on each thread has its own, and leaves a tenth of its core to others (§4.1). A
// budget from 100 on is the registrar's to say.
constexpr kaos_sched_config config(int be)
{
	kaos_sched_config c{};
	c.priority = of(be);
	c.kind = c.priority < of(kFirstFixed) ? KAOS_SCHED_TIMESHARE : KAOS_SCHED_FIXED;
	if (be >= kFirstFixed && be <= kMostFixed) {
		c.budget_ns = 90'000'000;
		c.period_ns = 100'000'000;
	}
	return c;
}

static_assert(of(0) == 0 && of(1) == 1 && of(5) == 17 && of(10) == 37 && of(15) == 57 &&
              of(19) == 73 && of(20) == 80 && of(40) == 100 && of(99) == 159 && of(100) == 192 &&
              of(110) == 222 && of(120) == 252 && of(-5) == 0 && of(500) == 252);
static_assert(back(0) == 0 && back(37) == 10 && back(38) == 10 && back(159) == 99 &&
              back(191) == 99 && back(255) == 120);
static_assert([] {
	for (int be = kLowest; be <= kHighest; be++) {
		if (back(of(be)) != be) {
			return false;
		}
	}
	return true;
}());

} // namespace kaos::priority
