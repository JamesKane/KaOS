// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The early page table (LLD-01.1 §4.2): the kernel image at its link address, identity
// gigapages for the jump, and the early window over the devicetree. The work is a template
// over how physical memory is read, so the kernel runs it at the load address with the MMU off
// (early.cpp) and early_map_test runs it over a byte array.
//
// Everything here is inlined into early_map, which lives in .text.boot: no call may leave the
// function, no local array (zero-initialisation would become a memset call), no switch.
#pragma once

#include "core_offsets.hpp"
#include "layout.hpp"

namespace kaos::crucible::early {

inline constexpr u32 PTES = 512;
inline constexpr u32 IMAGE_L0_TABLES = 16;
inline constexpr u32 DTB_MAGIC = 0xd00dfeed;

// The image, as offsets from its first byte; the linker script makes every boundary 4 KiB
// aligned (LLD-01.1 §3.2).
struct Image {
    u64 load_pa;      // __image_start's physical address
    u64 size;         // __image_end - __image_start
    u64 text_end;     // __text_end - __image_start: RX below
    u64 rodata_end;   // __rodata_end - __image_start: RO below, RW from here
};

// The static tables (all in .bss.pagetables), by pointer to write them and by physical address
// to link them. On the target, with the MMU off, each pointer is its physical address.
struct Tables {
    u64* root;
    u64* image_l1;
    u64* image_l0;      // IMAGE_L0_TABLES consecutive tables
    u64* trampoline;
    u64 root_pa;
    u64 image_l1_pa;
    u64 image_l0_pa;
};

[[gnu::always_inline]] inline u64 image_perm(const Image& img, u64 off)
{
#ifdef KAOS_EARLY_MAP_FLAW_RODATA_RX
    // The control of early_map_test (LLD-01.1 §8): .rodata mapped executable.
    if (off < img.rodata_end)
        return PTE_KERN_RX;
#else
    if (off < img.text_end)
        return PTE_KERN_RX;
    if (off < img.rodata_end)
        return PTE_KERN_RO;
#endif
    return PTE_KERN_RW;
}

[[gnu::always_inline]] inline void zero_table(u64* t, u32 n)
{
    for (u32 i = 0; i < n; i++)
        t[i] = 0;
}

// Returns 0, or the EARLY_E* code the entry assembly prints. Phys has
// `u32 read_be32(u64 pa)`.
template <class Phys>
[[gnu::always_inline]] inline u64 map(const Image& img, const Tables& t, u64 dtb_pa,
                                      EarlyResult* out, Phys& phys, bool clear_tables)
{
    using namespace layout;
    // Steps 1-3: the image's size and place, the devicetree pointer.
    if (img.size > KERNEL_IMAGE_MAX)
        return EARLY_E2_IMAGE_SIZE;
    if (img.load_pa > IDENT_PA_LIMIT - img.size)
        return EARLY_E4_IMAGE_HIGH;
    if (dtb_pa == 0 || (dtb_pa & 7) != 0 || dtb_pa >= IDENT_PA_LIMIT)
        return EARLY_E3_DEVICETREE;
    if (phys.read_be32(dtb_pa) != DTB_MAGIC)
        return EARLY_E3_DEVICETREE;

    // Step 4: the tables are .bss, already zero; debug builds clear them again.
    if (clear_tables) {
        zero_table(t.root, PTES);
        zero_table(t.image_l1, PTES);
        zero_table(t.image_l0, PTES * IMAGE_L0_TABLES);
        zero_table(t.trampoline, PTES);
    }

    // Step 5: the image at KERNEL_LINK_BASE, one 4 KiB leaf per page.
    t.root[root_index(KERNEL_LINK_BASE)] = pte_table(t.image_l1_pa);
    const u64 slices = (img.size + MEGA - 1) / MEGA;
    for (u64 k = 0; k < slices; k++)
        t.image_l1[k] = pte_table(t.image_l0_pa + k * PAGE_SIZE);
    for (u64 off = 0; off < img.size; off += PAGE_SIZE)
        t.image_l0[off >> 12] = pte_leaf(img.load_pa + off, image_perm(img, off));

    // Step 6: identity gigapages over the image, for the jump; dropped after it.
    const u64 i0 = img.load_pa >> 30;
    const u64 i1 = (img.load_pa + img.size - 1) >> 30;
    t.root[i0] = pte_leaf(i0 << 30, PTE_IDENT_RWX);
    if (i1 != i0)
        t.root[i1] = pte_leaf(i1 << 30, PTE_IDENT_RWX);
    out->ident0 = i0;
    out->ident1 = i1 != i0 ? i1 : EARLY_IDENT_NONE;

    // Step 7: the early window, two read-only gigapages from the devicetree's gigabyte.
    const u64 w = dtb_pa & ~(GIGA - 1);
    t.root[root_index(KVA_EARLY)] = pte_leaf(w, PTE_KERN_RO);
    t.root[root_index(KVA_EARLY) + 1] = pte_leaf(w + GIGA, PTE_KERN_RO);
    out->dtb_va = KVA_EARLY + (dtb_pa - w);

    // Step 8.
    out->offset = KERNEL_LINK_BASE - img.load_pa;
    out->satp = SATP_MODE_SV39 | (t.root_pa >> 12);
    return 0;
}

}  // namespace kaos::crucible::early
