// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "tlb.hpp"

#include <algorithm>

namespace kaos::crucible::host {

namespace {
unsigned levels(Paging p) { return p == Paging::sv48 ? 4 : 3; }
std::uint64_t vpn(VirtAddr va, unsigned i) { return va >> (12 + 9 * i) & 511; }
bool is_leaf(std::uint64_t pte) { return pte & (PTE_R | PTE_X); }
bool valid(std::uint64_t pte) { return (pte & PTE_V) && !(!(pte & PTE_R) && (pte & PTE_W)); }
}  // namespace

Walk walk(const PteReader& read, Paging paging, PhysAddr root, VirtAddr va)
{
    Walk w{};
    // The address must be canonical: bits above the top VPN copy its top bit.
    const unsigned top = 12 + 9 * levels(paging) - 1;
    const std::int64_t s = std::int64_t(va << (63 - top)) >> (63 - top);
    if (std::uint64_t(s) != va) return w;
    PhysAddr table = root;
    for (int i = int(levels(paging)) - 1; i >= 0; i--) {
        w.tables[w.ntables++] = table;
        std::uint64_t pte;
        if (!read(table + vpn(va, unsigned(i)) * 8, pte) || !valid(pte)) return w;
        if (is_leaf(pte)) {
            const std::uint64_t size = leaf_bytes(std::uint8_t(i));
            if (pte_pa(pte) & (size - 1)) return w;   // a misaligned superpage faults
            w.ok = true;
            w.level = std::uint8_t(i);
            w.pte = pte;
            w.pa = pte_pa(pte) | (va & (size - 1));
            return w;
        }
        if (i == 0) return w;                         // a pointer at the last level faults
        table = pte_pa(pte);
    }
    return w;
}

namespace {
void leaves(const PteReader& read, unsigned nlev, PhysAddr table, int level, VirtAddr base,
            std::vector<PhysAddr>& path, const std::function<void(VirtAddr, const Walk&)>& f)
{
    path.push_back(table);
    for (std::uint64_t e = 0; e < 512; e++) {
        std::uint64_t pte;
        if (!read(table + e * 8, pte) || !valid(pte)) continue;
        VirtAddr va = base | e << (12 + 9 * unsigned(level));
        if (level == int(nlev) - 1 && (va >> (12 + 9 * nlev - 1) & 1))   // sign-extend the top half
            va |= ~0ull << (12 + 9 * nlev);
        if (is_leaf(pte)) {
            Walk w{};
            w.ok = !(pte_pa(pte) & (leaf_bytes(std::uint8_t(level)) - 1));
            if (!w.ok) continue;
            w.level = std::uint8_t(level);
            w.pte = pte;
            w.pa = pte_pa(pte);
            for (PhysAddr t : path) w.tables[w.ntables++] = t;
            f(va, w);
        } else if (level > 0) {
            leaves(read, nlev, pte_pa(pte), level - 1, va, path, f);
        }
    }
    path.pop_back();
}
}  // namespace

void for_each_leaf(const PteReader& read, Paging paging, PhysAddr root,
                   const std::function<void(VirtAddr, const Walk&)>& f)
{
    std::vector<PhysAddr> path;
    leaves(read, levels(paging), root, int(levels(paging)) - 1, 0, path, f);
}

void Tlb::insert(const TlbEntry& e)
{
    for (TlbEntry& x : entries)
        if (x.page == e.page && x.level == e.level && x.root == e.root &&
            (x.global ? e.global : x.asid == e.asid)) {
            x = e;
            return;
        }
    entries.push_back(e);
}

const TlbEntry* Tlb::lookup(std::uint16_t asid, VirtAddr va) const
{
    for (const TlbEntry& x : entries)
        if ((x.global || x.asid == asid) && va >= x.page && va - x.page < leaf_bytes(x.level)) return &x;
    return nullptr;
}

void Tlb::flush(std::optional<std::uint16_t> asid, std::optional<VirtAddr> va)
{
    std::erase_if(entries, [&](const TlbEntry& x) {
        if (asid && (x.global || x.asid != *asid)) return false;
        if (va && !(*va >= x.page && *va - x.page < leaf_bytes(x.level))) return false;
        return true;
    });
    if (!va)
        std::erase_if(cached_nonleaf, [&](const NonLeaf& n) { return !asid || n.asid == *asid; });
}

}  // namespace kaos::crucible::host
