// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// check-atomics' control for rule 2 (LLD-01.3 §4.4): an 8-bit atomic add, which without Zabha
// becomes a masked lr.w/sc.w loop outside kstd::cas.
#include <atomic>
#include <cstdint>

extern "C" std::uint8_t fixture_narrow(std::atomic<std::uint8_t>& a)
{
    return a.fetch_add(1, std::memory_order_relaxed);
}
