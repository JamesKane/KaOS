// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Crucible-Host's machine description (LLD-01.8 §2, §4.7): what a test's machine looks like.
// The devicetree writer turns it into a blob the real reader parses.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace kaos::crucible::host {

using PhysAddr = std::uint64_t;
using VirtAddr = std::uint64_t;
using Nanos = std::uint64_t;

enum class Mode : std::uint8_t { sequential, threaded, checked };
enum class Paging : std::uint8_t { sv39, sv48 };
enum class Intc : std::uint8_t { plic, aia };
enum class Feature : std::uint8_t { zicbom, zicboz, svpbmt, sstc, v, count_ };

struct Bank {
    PhysAddr base;
    std::uint64_t bytes;
};

struct Config {
    std::uint32_t cores = 4;
    std::vector<Bank> ram{{0x8000'0000, 256ull << 20}};
    std::vector<Bank> reserved;          // /reserved-memory children, no-map
    std::uint64_t timebase_hz = 10'000'000;
    Paging paging = Paging::sv39;
    std::uint32_t asid_bits = 16;
    std::uint16_t cbom_block = 64;
    std::uint32_t features = (1u << unsigned(Feature::count_)) - 1;   // all on
    std::uint32_t vlen = 256;
    Intc intc = Intc::plic;
    std::uint32_t intc_sources = 96;
    PhysAddr uart = 0x1000'0000;
    std::uint32_t uart_reg_shift = 0;
    Mode mode = Mode::sequential;
    std::uint64_t seed = 0;
    bool shuffle = false;                // pick a seeded random core instead of the lowest
    bool tlb_prefetch = true;            // §4.4: fill every valid leaf on each return to user
    std::uint32_t evict_rate_ppm = 0;    // §4.8: the DMA model's random early write-backs
    std::string dtb_file;                // non-empty: boot on this blob instead of the writer's
    std::uint64_t dtb_boot_hart = 0;     // the boot hart's id in dtb_file
    std::size_t record_capacity = 1u << 20;

    bool has(Feature f) const { return features >> unsigned(f) & 1; }
    std::uint64_t hartid(std::uint32_t core) const { return 0x100 + core; }   // core != hart
};

}  // namespace kaos::crucible::host
