// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What tests/h3's program (probe.cpp) can be told to be: its first start word, and then `kArg`.
#pragma once

#include <kaos/syshost/area.hpp>

namespace probe {

enum Mode : std::uint64_t {
	kFillFlush,
	kDirty,
	kMaxMap,
	kPrivate,
	kPreempt,
	kInversion,
	kResumeAt,
	kBusy,  // threads in every slot state, to be killed
	kAbort, // one thread aborts as another unmaps
	kLeak,
	kClean,
	kOverrun,
	kEdges, // arg: the row of §4.10's table
	kRace,  // arg: 1 with a lock
	kTimers,
	kCallCost,
	kNull,
};

inline constexpr std::uint64_t kDirtyVa = kaos::syshost::kWindowBase + 0x7000'0000;
inline constexpr std::uint64_t kDirtyPages = 32;

} // namespace probe
