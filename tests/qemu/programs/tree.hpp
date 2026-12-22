// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What tree.cpp and the root of its tree, treepeer.cpp, agree on.
#pragma once

#include "p1.hpp"

#include <kaos/abi/ipc.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>

namespace p1 {

enum TreeWord : u32 { kReport }; // the root's start word: an endpoint that takes what it made

inline constexpr u32 kChildren = 50;
// What each child has: 10 000 objects in all, and more of each kind in two rounds than its arena
// has at 1 GiB.
inline constexpr u32 kMemories = 130, kSignals = 30, kEndpoints = 10, kSets = 6, kDoorbells = 24;
static_assert((kMemories + kSignals + kEndpoints + kSets + kDoorbells) * kChildren == 10'000);

// The report's calls: three children's handles each, then one memory of the first child's.
enum ReportTag : u64 { kHandles, kMemory, kDone };

} // namespace p1
