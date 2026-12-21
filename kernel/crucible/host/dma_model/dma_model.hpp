// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The non-coherent DMA model (LLD-01.8 §4.8, LLD-01.3 §8.4): a shadow state per cache block of
// the ranges a test declares non-coherent, so a missing clean, flush or dma_fence fails on the
// host although QEMU's DMA is coherent. Shared with the driver tests (kaos_dma_model).
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace kaos::crucible::host {

class DmaModel {
public:
    enum class State : std::uint8_t { Clean, CpuDirty, CpuCached, DeviceWrote };

    void configure(std::uint32_t block, std::uint64_t seed, std::uint32_t evict_rate_ppm);
    void declare_noncoherent(std::uint64_t pa, std::uint64_t len);
    bool covers(std::uint64_t pa) const;

    // The CPU's side: accesses, and the maintenance Crucible records.
    void cpu_write(std::uint64_t pa, std::uint64_t len);
    void cpu_read(std::uint64_t pa, std::uint64_t len);
    void cbo_clean(std::uint64_t pa, std::uint64_t len);
    void cbo_flush(std::uint64_t pa, std::uint64_t len);
    void cbo_inval(std::uint64_t pa, std::uint64_t len);
    void dma_fence();
    // A fake device's side.
    void device_read(std::uint64_t pa, std::uint64_t len);
    void device_write(std::uint64_t pa, std::uint64_t len);

    State state(std::uint64_t pa) const;
    const std::vector<std::string>& violations() const { return violations_; }
    const std::vector<std::string>& warnings() const { return warnings_; }
    void clear_reports() { violations_.clear(); warnings_.clear(); }

private:
    struct Block {
        State state = State::Clean;
        bool cpu_copy = false;          // the CPU may hold the line
        std::uint64_t clean_epoch = 0;  // the fence epoch in which it was last cleaned (0: never)
    };
    template <class F> void each(std::uint64_t pa, std::uint64_t len, bool maintenance, F&& f);
    void maybe_evict();
    void violation(const char* what, std::uint64_t block);

    std::uint32_t block_ = 64;
    std::uint64_t rng_ = 0x9E3779B97F4A7C15;
    std::uint32_t evict_ppm_ = 0;
    std::uint64_t epoch_ = 1;           // dma_fence moves it on
    std::vector<std::pair<std::uint64_t, std::uint64_t>> ranges_;   // [base, end)
    std::unordered_map<std::uint64_t, Block> blocks_;
    std::vector<std::string> violations_, warnings_;
};

}  // namespace kaos::crucible::host
