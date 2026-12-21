// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Crucible-Host's cache maintenance (LLD-01.8 §5.1 "Caches"): the same block walk as RV64, each
// block's operation recorded by the calling thread's machine, which feeds its DMA model (§4.8).
// Facts are per process; tests set them.
#include <crucible/barrier.hpp>
#include <crucible/cache_range.hpp>

#include <cstring>

#include "machine.hpp"

namespace kaos::crucible::cache {

namespace {
CacheFacts g_facts{};
}  // namespace

void record(Op op, std::uintptr_t addr)
{
    host::HostMachine* m = host::current_machine();
    if (!m) return;
    using host::Kind;
    switch (op) {
        case Op::Clean: m->cache_event(Kind::cbo_clean, addr, g_facts.cbom_block); break;
        case Op::Flush: m->cache_event(Kind::cbo_flush, addr, g_facts.cbom_block); break;
        case Op::ZeroFrame: m->cache_event(Kind::cbo_zero, addr, 4096); break;
        case Op::IcacheLocal: m->cache_event(Kind::fence_i, 0, 0); break;
        case Op::DmaFence:
            m->cache_event(Kind::dma_fence, 0, 0);
            m->dma().dma_fence();
            break;
    }
}

const CacheFacts& facts() { return g_facts; }
void set_facts(const CacheFacts& f) { g_facts = f; }

void clean(const void* p, std::size_t n)
{
    if (g_facts.cbom_block == 0) return;
    for_each_block(p, n, g_facts.cbom_block, [](std::uintptr_t a) { record(Op::Clean, a); });
    if (host::HostMachine* m = host::current_machine()) m->cache_range(host::Kind::cbo_clean, p, n);
}

void flush(const void* p, std::size_t n)
{
    if (g_facts.cbom_block == 0) return;
    for_each_block(p, n, g_facts.cbom_block, [](std::uintptr_t a) { record(Op::Flush, a); });
    if (host::HostMachine* m = host::current_machine()) m->cache_range(host::Kind::cbo_flush, p, n);
}

void zero_frame(void* frame)
{
    std::memset(frame, 0, 4096);
    record(Op::ZeroFrame, reinterpret_cast<std::uintptr_t>(frame));
    if (host::HostMachine* m = host::current_machine()) m->cache_range(host::Kind::cbo_zero, frame, 4096);
}

}  // namespace kaos::crucible::cache
