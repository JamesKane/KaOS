// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Crucible-Host's cache maintenance (LLD-01.8 §5.1 "Caches"): the same block walk as RV64, each
// block's operation recorded through the test's hook. Facts are per process; tests set them.
#include <crucible/barrier.hpp>
#include <crucible/cache_range.hpp>

#include <atomic>
#include <cstring>

namespace kaos::crucible::cache {

namespace {
CacheFacts g_facts{};
std::atomic<Hook> g_hook{nullptr};
}  // namespace

void set_hook(Hook h) { g_hook.store(h, std::memory_order_release); }

void record(Op op, std::uintptr_t addr)
{
    if (Hook h = g_hook.load(std::memory_order_acquire))
        h(op, addr);
}

const CacheFacts& facts() { return g_facts; }
void set_facts(const CacheFacts& f) { g_facts = f; }

void clean(const void* p, std::size_t n)
{
    if (g_facts.cbom_block != 0)
        for_each_block(p, n, g_facts.cbom_block, [](std::uintptr_t a) { record(Op::Clean, a); });
}

void flush(const void* p, std::size_t n)
{
    if (g_facts.cbom_block != 0)
        for_each_block(p, n, g_facts.cbom_block, [](std::uintptr_t a) { record(Op::Flush, a); });
}

void zero_frame(void* frame)
{
    std::memset(frame, 0, 4096);
    record(Op::ZeroFrame, reinterpret_cast<std::uintptr_t>(frame));
}

}  // namespace kaos::crucible::cache
