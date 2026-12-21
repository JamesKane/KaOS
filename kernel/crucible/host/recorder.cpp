// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "recorder.hpp"

#include <cstdio>

namespace kaos::crucible::host {

const char* kind_name(Kind k)
{
    static const char* const names[] = {
        "satp_write", "sfence", "sfence_all", "ipi_send", "ipi_take", "timer_arm", "timer_fire",
        "cbo_clean", "cbo_flush", "cbo_inval", "cbo_zero", "dma_fence", "fence_i", "sbi_call",
        "line_mask", "line_unmask", "line_claim", "line_complete", "idle", "console", "panic",
        "frame_free", "frame_alloc", "core_start", "fault_injected", "deliver",
    };
    static_assert(sizeof names / sizeof names[0] == std::size_t(Kind::deliver) + 1);
    return names[std::size_t(k)];
}

std::uint64_t Recorder::add(std::uint32_t core, Kind k, std::uint64_t a0, std::uint64_t a1,
                            std::uint64_t a2, std::uint64_t a3)
{
    std::lock_guard g(mu_);
    Record r{next_++, core, k, {a0, a1, a2, a3}};
    if (ring_.size() < cap_) {
        ring_.push_back(r);
    } else {
        ring_[head_] = r;
        head_ = (head_ + 1) % cap_;
        dropped_++;
    }
    return r.seq;
}

std::uint64_t Recorder::mark() const
{
    std::lock_guard g(mu_);
    return next_;
}

std::vector<Record> Recorder::since(std::uint64_t mark) const
{
    std::lock_guard g(mu_);
    std::vector<Record> out;
    for (std::size_t i = 0; i < ring_.size(); i++) {
        const Record& r = ring_[(head_ + i) % ring_.size()];
        if (r.seq >= mark) out.push_back(r);
    }
    return out;
}

std::size_t Recorder::count(Kind k, std::uint32_t core) const
{
    std::lock_guard g(mu_);
    std::size_t n = 0;
    for (const Record& r : ring_)
        if (r.kind == k && (core == ~0u || r.core == core)) n++;
    return n;
}

std::uint64_t Recorder::dropped() const
{
    std::lock_guard g(mu_);
    return dropped_;
}

std::string Recorder::dump_last(std::size_t n) const
{
    std::lock_guard g(mu_);
    std::string s;
    const std::size_t total = ring_.size(), first = total > n ? total - n : 0;
    for (std::size_t i = first; i < total; i++) {
        const Record& r = ring_[(head_ + i) % total];
        char line[160];
        std::snprintf(line, sizeof line, "  #%llu core %d %s %#llx %#llx %#llx %#llx\n",
                      (unsigned long long)r.seq, r.core == ~0u ? -1 : int(r.core), kind_name(r.kind),
                      (unsigned long long)r.args[0], (unsigned long long)r.args[1],
                      (unsigned long long)r.args[2], (unsigned long long)r.args[3]);
        s += line;
    }
    return s;
}

}  // namespace kaos::crucible::host
