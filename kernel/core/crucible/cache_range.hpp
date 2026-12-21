// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The block walk behind cache::clean and cache::flush (LLD-01.3 §4.5): one operation per cache
// block that overlaps [p, p + n), from the block containing p, no fence inside the loop. Shared
// by Crucible-RV64 (one CMO per block) and Crucible-Host (one recorded operation per block).
#pragma once

#include <cstddef>
#include <cstdint>

namespace kaos::crucible::cache {

// `block` is a power of two; `op(address)` is called once per block, in ascending order.
template <class Op>
inline void for_each_block(const void* p, std::size_t n, std::uint32_t block, Op op)
{
    if (n == 0)
        return;
    const std::uintptr_t start = reinterpret_cast<std::uintptr_t>(p);
    const std::uintptr_t end = start + n;   // one past the last byte
    for (std::uintptr_t a = start & ~std::uintptr_t(block - 1); a < end; a += block)
        op(a);
}

}  // namespace kaos::crucible::cache
