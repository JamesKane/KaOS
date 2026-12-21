// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// layout_test (LLD-01.1 §2, §3.4, §5, §8): layout.hpp's static_asserts compile (including it is
// the test); the root indices computed from the constants match §2.2's table; the regions do
// not overlap; the per-core areas fit; the Core record's offsets are §3.4's.
#include <core_offsets.hpp>
#include <layout.hpp>

#include <kaos/ktest/ktest.hpp>

#include <cstddef>

using namespace kaos::crucible;
using namespace kaos::crucible::layout;

KTEST_CASE(layout, root_indices)
{
    // §2.2: region, first and last Sv39 root entry.
    struct Region {
        uptr start;
        uptr end;   // inclusive
        u32 first, last;
    } regions[] = {
        {DMAP_BASE_SV39, KVA_FRAMES - 1, 256, 383},
        {KVA_FRAMES, KVA_ARENAS - 1, 384, 399},
        {KVA_ARENAS, KVA_PERCORE - 1, 400, 431},
        {KVA_PERCORE, KVA_RESERVED - 1, 432, 439},
        {KVA_RESERVED, KVA_DEVICE - 1, 440, 447},
        {KVA_DEVICE, KVA_EARLY - 1, 448, 507},
        {KVA_EARLY, KERNEL_LINK_BASE - 1, 508, 509},
        {KERNEL_LINK_BASE, ~uptr(0), 510, 511},
    };
    uptr next = DMAP_BASE_SV39;
    for (const Region& r : regions) {
        CHECK(root_index(r.start) == r.first);
        CHECK(root_index(r.end) == r.last);
        CHECK(r.start == next);   // contiguous, in order, no overlap
        next = r.end + 1;
    }
    CHECK(next == 0);   // the last region ends at the top
    CHECK(KVA_ARENAS - KVA_FRAMES == 16 * GIGA);
    CHECK(KVA_PERCORE - KVA_ARENAS == 32 * GIGA);
    CHECK(KVA_DEVICE - KVA_RESERVED == 8 * GIGA);
    CHECK(KVA_EARLY - KVA_DEVICE == 60 * GIGA);
    CHECK(DMAP_END - DMAP_BASE_SV39 + 1 == 128 * GIGA);
    // Under Sv48 the direct map is L3 entries 509-511's span below the frame window.
    CHECK(((DMAP_BASE_SV48 >> 39) & 511) == 509);
    CHECK(DMAP_END + 1 == KVA_FRAMES);
}

KTEST_CASE(layout, user_window)
{
    CHECK(USER_BASE == 0x10000);
    CHECK(user_top(VmMode::Sv39) == 0x0000'003F'FFFF'E000);
    CHECK(user_top(VmMode::Sv48) == 0x0000'7FFF'FFFF'E000);
    // The support page is the second-last page of the lower half; the last is a guard.
    CHECK(support_page(VmMode::Sv39) + 2 * PAGE_SIZE == uptr(1) << 38);
    CHECK(support_page(VmMode::Sv48) + 2 * PAGE_SIZE == uptr(1) << 47);
    CHECK(root_index(support_page(VmMode::Sv39)) == 255);
}

KTEST_CASE(layout, percore)
{
    CHECK(percore(0) == KVA_PERCORE);
    CHECK(percore(1) - percore(0) == 0x10000);
    CHECK(percore(MAX_CORES_LAYOUT - 1) + PERCORE_STRIDE <= KVA_RESERVED);
    CHECK(MAX_CORES <= MAX_CORES_LAYOUT);
    // §3.3: guard, kernel stack, guard, emergency stack, guard, record.
    CHECK(PERCORE_KSTACK_TOP - PERCORE_KSTACK == KSTACK_SIZE);
    CHECK(PERCORE_ESTACK_TOP - PERCORE_ESTACK == ESTACK_SIZE);
    CHECK(PERCORE_ESTACK - PERCORE_KSTACK_TOP == PAGE_SIZE);   // guard between
    CHECK(PERCORE_RECORD - PERCORE_ESTACK_TOP == PAGE_SIZE);
    CHECK(PERCORE_KSTACK == PAGE_SIZE);
    CHECK(PERCORE_RECORD + sizeof(Core) <= PERCORE_STRIDE);
}

KTEST_CASE(layout, core_record)
{
    CHECK(sizeof(Core) == 4096);
    CHECK(offsetof(Core, cur_frame) == 0);
    CHECK(offsetof(Core, kstack_top) == 8);
    CHECK(offsetof(Core, kstack_limit) == 16);
    CHECK(offsetof(Core, scratch) == 24);
    CHECK(offsetof(Core, emergency_top) == 32);
    CHECK(offsetof(Core, fp_owner) == 40);
    CHECK(offsetof(Core, vec_owner_serial) == 64);
    CHECK(offsetof(Core, self) == 72);
    CHECK(offsetof(Core, index) == 80);
    CHECK(offsetof(Core, hartid) == 88);
    CHECK(offsetof(Core, current) == 96);
    CHECK(offsetof(Core, intc_) == 1920);
    CHECK(offsetof(Core, tlb_) == 1984);
    CHECK(offsetof(Core, req_) == 2048);
    CHECK(offsetof(Core, reserved_) == 2624);
    CHECK(sizeof(EarlyResult) == 40);
}

KTEST_CASE(layout, pte_encoding)
{
    // §2.1: the permission sets and the PPN field.
    CHECK(PTE_KERN_RX == 0xEB);
    CHECK(PTE_KERN_RO == 0xE3);
    CHECK(PTE_KERN_RW == 0xE7);
    CHECK(PTE_IDENT_RWX == 0xCF);
    CHECK(pte_leaf(0x8020'0000, PTE_KERN_RW) == ((u64(0x80200) << 10) | 0xE7));
    CHECK(pte_pa(pte_leaf(0x12'3456'7000, PTE_KERN_RO)) == 0x12'3456'7000);
    CHECK(pte_table(0x8000'1000) == ((u64(0x80001) << 10) | 1));
    CHECK(SATP_MODE_SV39 == 0x8000'0000'0000'0000);
}
