// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "dma_model.hpp"

#include <cstdio>

namespace kaos::crucible::host {

void DmaModel::configure(std::uint32_t block, std::uint64_t seed, std::uint32_t evict_rate_ppm)
{
    block_ = block ? block : 64;
    rng_ = seed * 0x9E3779B97F4A7C15 + 1;
    evict_ppm_ = evict_rate_ppm;
}

void DmaModel::declare_noncoherent(std::uint64_t pa, std::uint64_t len)
{
    ranges_.push_back({pa, pa + len});
}

bool DmaModel::covers(std::uint64_t pa) const
{
    for (auto [b, e] : ranges_)
        if (pa >= b && pa < e) return true;
    return false;
}

void DmaModel::violation(const char* what, std::uint64_t block)
{
    char s[160];
    std::snprintf(s, sizeof s, "%s (block %#llx)", what, (unsigned long long)block);
    violations_.push_back(s);
}

// Calls f(block address, Block&) for each block [pa, pa + len) touches inside a declared range.
// A maintenance range that does not cover whole blocks covers the blocks it touches, as cbo.*
// does; the model warns, since the rest of such a block is someone else's data.
template <class F>
void DmaModel::each(std::uint64_t pa, std::uint64_t len, bool maintenance, F&& f)
{
    if (len == 0) return;
    const std::uint64_t first = pa & ~std::uint64_t(block_ - 1);
    const std::uint64_t end = (pa + len + block_ - 1) & ~std::uint64_t(block_ - 1);
    if (maintenance && (first != pa || end != pa + len) && covers(pa)) {
        char s[160];
        std::snprintf(s, sizeof s, "partial block: [%#llx, %#llx) shares a cache block with other data",
                      (unsigned long long)pa, (unsigned long long)(pa + len));
        warnings_.push_back(s);
    }
    for (std::uint64_t b = first; b < end; b += block_)
        if (covers(b)) f(b, blocks_[b]);
    maybe_evict();
}

void DmaModel::maybe_evict()
{
    if (evict_ppm_ == 0) return;
    for (auto& [addr, bl] : blocks_) {
        rng_ ^= rng_ << 13;
        rng_ ^= rng_ >> 7;
        rng_ ^= rng_ << 17;
        if (bl.state == State::CpuDirty && rng_ % 1'000'000 < evict_ppm_) {   // written back early
            bl.state = State::Clean;
            bl.cpu_copy = true;
        }
    }
}

void DmaModel::cpu_write(std::uint64_t pa, std::uint64_t len)
{
    each(pa, len, false, [&](std::uint64_t, Block& bl) {
        bl.state = State::CpuDirty;
        bl.cpu_copy = true;
        bl.clean_epoch = 0;
    });
}

void DmaModel::cpu_read(std::uint64_t pa, std::uint64_t len)
{
    each(pa, len, false, [&](std::uint64_t b, Block& bl) {
        if (bl.state == State::DeviceWrote && bl.cpu_copy) violation("stale CPU read of a block a device wrote", b);
        if (bl.state != State::CpuDirty) bl.state = State::CpuCached;
        bl.cpu_copy = true;
    });
}

void DmaModel::cbo_clean(std::uint64_t pa, std::uint64_t len)
{
    each(pa, len, true, [&](std::uint64_t, Block& bl) {
        if (bl.state == State::CpuDirty) bl.state = State::CpuCached;
        bl.clean_epoch = epoch_;
    });
}

void DmaModel::cbo_flush(std::uint64_t pa, std::uint64_t len)
{
    each(pa, len, true, [&](std::uint64_t, Block& bl) {
        bl.state = State::Clean;
        bl.cpu_copy = false;
        bl.clean_epoch = epoch_;
    });
}

void DmaModel::cbo_inval(std::uint64_t pa, std::uint64_t len)
{
    each(pa, len, true, [&](std::uint64_t b, Block& bl) {
        if (bl.state == State::CpuDirty) violation("invalidate discarded CPU writes", b);
        bl.state = State::Clean;
        bl.cpu_copy = false;
    });
}

void DmaModel::dma_fence() { epoch_++; }

void DmaModel::device_read(std::uint64_t pa, std::uint64_t len)
{
    each(pa, len, false, [&](std::uint64_t b, Block& bl) {
        if (bl.state == State::CpuDirty)
            violation("device read a block the CPU has not cleaned", b);
        else if (bl.clean_epoch == epoch_)
            violation("descriptor published without dma_fence", b);
    });
}

void DmaModel::device_write(std::uint64_t pa, std::uint64_t len)
{
    each(pa, len, false, [&](std::uint64_t b, Block& bl) {
        if (bl.state == State::CpuDirty) violation("device and CPU both own a block", b);
        bl.state = State::DeviceWrote;
    });
}

DmaModel::State DmaModel::state(std::uint64_t pa) const
{
    auto it = blocks_.find(pa & ~std::uint64_t(block_ - 1));
    return it == blocks_.end() ? State::Clean : it->second.state;
}

}  // namespace kaos::crucible::host
