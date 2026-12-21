// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Cache maintenance on Crucible-RV64 (LLD-01.3 §4.5, §4.6): range cleans and flushes, one CMO
// per block with no fence inside the loop (the caller's trailing fence orders them all), and
// frame zeroing. No `cbo.inval` anywhere (HLD-01-D8).
#include <crucible/barrier.hpp>
#include <crucible/cache_range.hpp>

namespace kaos::crucible::cache {

namespace {
constinit CacheFacts g_facts{};
}

const CacheFacts& facts() { return g_facts; }

void set_facts(const CacheFacts& f) { g_facts = f; }

// Without a usable Zicbom there is nothing to clean with: non-coherent DMA is refused before
// any buffer reaches here (§4.8), and coherent DMA needs no maintenance.
void clean(const void* p, std::size_t n)
{
    if (g_facts.cbom_block != 0)
        for_each_block(p, n, g_facts.cbom_block, cbo_clean);
}

void flush(const void* p, std::size_t n)
{
    if (g_facts.cbom_block != 0)
        for_each_block(p, n, g_facts.cbom_block, cbo_flush);
}

// K.43: 4096 / cboz_block `cbo.zero`s with Zicboz, else an 8-word store loop. Either way the
// zeros may sit dirty in the cache, which is why §4.5 never invalidates.
void zero_frame(void* frame)
{
    const auto base = reinterpret_cast<std::uintptr_t>(frame);
    if (g_facts.cboz_block != 0) {
        for (std::uintptr_t a = base; a < base + 4096; a += g_facts.cboz_block)
            cbo_zero(a);
        return;
    }
    // Plain stores: -fno-builtin keeps the loop a loop (no memset call).
    auto* w = static_cast<std::uint64_t*>(frame);
    for (unsigned i = 0; i < 4096 / 8; i += 8) {
        w[i + 0] = 0;
        w[i + 1] = 0;
        w[i + 2] = 0;
        w[i + 3] = 0;
        w[i + 4] = 0;
        w[i + 5] = 0;
        w[i + 6] = 0;
        w[i + 7] = 0;
    }
}

}  // namespace kaos::crucible::cache
