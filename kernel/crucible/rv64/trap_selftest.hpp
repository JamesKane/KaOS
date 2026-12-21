// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The trap self-test (trap_selftest.cpp): runs utest.S in U-mode, prints one line, parks.
#pragma once

#include <crucible/barrier.hpp>

#include "core_offsets.hpp"

namespace kaos::boot {
struct BootFacts;
}

namespace kaos::crucible {
[[noreturn]] void trap_selftest(Core& c, const boot::BootFacts& facts, const CacheFacts& cache);
}
