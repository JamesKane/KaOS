// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Koids (LLD-02.3 §4.14): 64-bit, unique for the boot, never reused, never 0. One global
// counter; each core takes kKoidBlock at a time with one relaxed fetch_add and hands them out
// alone, so the counter is touched once per 256 creates and koids roughly increase. No wrap:
// 2^64 at one a nanosecond is 584 years.
#pragma once

#include "kaos/object/object.hpp"
#include "kaos/sync/world.hpp"

namespace kaos::object {

struct KoidSource {
    alignas(64) u64 next = 1;
};
struct KoidBlock {   // per core
    u64 next = 0, end = 0;
};

template <sync::World W>
u64 next_koid(KoidSource& src, KoidBlock& b)
{
    if (b.next == b.end) {
        b.next = W::fetch_add(&src.next, kKoidBlock, sync::Order::relaxed);
        b.end = b.next + kKoidBlock;
    }
    return b.next++;
}

}  // namespace kaos::object
