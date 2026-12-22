// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The trap self-test (trap_selftest.cpp): runs utest.S in U-mode, prints two lines, and
// goes on to boot_finish.
#pragma once

#include "core_offsets.hpp"

#include <crucible/barrier.hpp>

namespace kaos::boot {
struct BootFacts;
}

namespace kaos::crucible {
[[noreturn]] void trap_selftest(Core& c, const boot::BootFacts& facts, const CacheFacts& cache);
[[noreturn]] void boot_finish(); // boot.cpp: the last step, into the scheduler
} // namespace kaos::crucible
