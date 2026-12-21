// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The recorder (LLD-01.8 §3.4): every Crucible call the core makes, in order. A bounded ring:
// past its capacity the oldest records go, counted in `dropped`. A mutex makes it safe for the
// cores of a threaded machine and for tests that call Crucible from host threads.
#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace kaos::crucible::host {

enum class Kind : std::uint8_t {
    satp_write, sfence, sfence_all, ipi_send, ipi_take, timer_arm, timer_fire, cbo_clean, cbo_flush,
    cbo_inval, cbo_zero, dma_fence, fence_i, sbi_call, line_mask, line_unmask, line_claim,
    line_complete, idle, console, panic, frame_free, frame_alloc, core_start, fault_injected,
    deliver,
};
const char* kind_name(Kind k);

struct Record {
    std::uint64_t seq;
    std::uint32_t core;   // ~0u: not on a core (the test)
    Kind kind;
    std::uint64_t args[4];
};

class Recorder {
public:
    explicit Recorder(std::size_t capacity = 1u << 20) : cap_(capacity ? capacity : 1) {}
    std::uint64_t add(std::uint32_t core, Kind k, std::uint64_t a0 = 0, std::uint64_t a1 = 0,
                      std::uint64_t a2 = 0, std::uint64_t a3 = 0);
    std::uint64_t mark() const;                                    // the next sequence number
    std::vector<Record> since(std::uint64_t mark) const;           // records with seq >= mark
    std::size_t count(Kind k, std::uint32_t core = ~0u) const;     // ~0u: any core
    std::uint64_t dropped() const;
    std::string dump_last(std::size_t n) const;                    // for failure output

private:
    mutable std::mutex mu_;
    std::size_t cap_;
    std::vector<Record> ring_;
    std::size_t head_ = 0;            // the oldest record, once the ring is full
    std::uint64_t next_ = 0;
    std::uint64_t dropped_ = 0;
};

}  // namespace kaos::crucible::host
