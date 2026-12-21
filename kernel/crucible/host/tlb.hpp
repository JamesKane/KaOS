// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The MMU and TLB model (LLD-01.8 §3.3, §4.4). The walker is the hardware's: Sv39 or Sv48 over
// the machine's fake physical memory, as the privileged specification's translation algorithm
// reads it. Each core's TLB holds every translation the host performed on its behalf, and in
// prefetch mode every valid leaf of the active space on each return to user mode: a real TLB
// may hold any of them. Checks T1-T5 read the TLBs: T4 (an ASID number given again while a core
// still holds the old space's entries under it) and T5 (a global entry the kernel tables no longer
// allow) came with M3.tables.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "config.hpp"

namespace kaos::crucible::host {

inline constexpr std::uint64_t PTE_V = 1, PTE_R = 2, PTE_W = 4, PTE_X = 8, PTE_U = 16, PTE_G = 32,
                               PTE_A = 64, PTE_D = 128;
constexpr std::uint64_t pte_pa(std::uint64_t pte) { return (pte >> 10 & ((1ull << 44) - 1)) << 12; }
constexpr std::uint64_t make_pte(std::uint64_t pa, std::uint64_t flags) { return (pa >> 12) << 10 | flags; }

struct Walk {
    bool ok;                      // a valid leaf
    std::uint64_t pa;             // the translated address
    std::uint8_t level;           // 0: 4 KiB, 1: 2 MiB, 2: 1 GiB, 3: 512 GiB
    std::uint64_t pte;
    std::uint64_t tables[4];      // the table pages the walk read, root first
    std::uint8_t ntables;
};

// Reads one PTE: false if the address is not RAM (the walk fails, as an access fault would).
using PteReader = std::function<bool(PhysAddr, std::uint64_t&)>;

Walk walk(const PteReader& read, Paging paging, PhysAddr root, VirtAddr va);
// Every valid leaf reachable from `root`, in address order (for prefetch).
void for_each_leaf(const PteReader& read, Paging paging, PhysAddr root,
                   const std::function<void(VirtAddr, const Walk&)>& f);
constexpr std::uint64_t leaf_bytes(std::uint8_t level) { return 4096ull << (9 * level); }

struct TlbEntry {
    std::uint16_t asid;
    bool global;
    VirtAddr page;                // aligned to the leaf size
    std::uint8_t level;
    std::uint64_t pte;
    PhysAddr root;                // the space it was filled from
    std::uint64_t fill_seq;
};

struct Tlb {
    std::vector<TlbEntry> entries;
    struct NonLeaf {
        std::uint16_t asid;
        PhysAddr table;           // a table page the walker read
    };
    std::vector<NonLeaf> cached_nonleaf;

    void insert(const TlbEntry& e);
    const TlbEntry* lookup(std::uint16_t asid, VirtAddr va) const;
    // sfence.vma: `va` and `asid` both optional (nullopt = all). An address fence removes leaves
    // only; a fence of all addresses removes the non-leaf entries too. Global entries go only
    // when no ASID is given.
    void flush(std::optional<std::uint16_t> asid, std::optional<VirtAddr> va);
};

}  // namespace kaos::crucible::host
