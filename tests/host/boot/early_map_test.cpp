// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// early_map_test (LLD-01.1 §4.2, §8): the early page table, built over host arrays standing for
// physical memory, then walked as an Sv39 MMU would walk it. Every image page maps to its
// physical page with its section's permission; the identity and window entries are as §4.2;
// E2-E4 fall exactly at their boundaries. The control build maps .rodata RX and must fail.
#include <early_map.hpp>
#include <kaos/ktest/ktest.hpp>

#include <cstdio>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace kaos::crucible;
using kaos::crucible::early::IMAGE_L0_TABLES;
using kaos::crucible::early::PTES;

namespace {

const char* msg(const std::string& s)
{
    static char buf[8][256];
    static unsigned next;
    char* m = buf[next++ % 8];
    std::snprintf(m, 256, "%s", s.c_str());
    return m;
}

std::string hex(u64 v)
{
    char b[24];
    std::snprintf(b, sizeof b, "%#llx", static_cast<unsigned long long>(v));
    return b;
}

// Physical memory: only the devicetree's magic is ever read.
struct FakePhys {
    u64 dtb_pa = 0;
    u32 magic = early::DTB_MAGIC;
    u32 read_be32(u64 pa) const { return pa == dtb_pa ? magic : 0; }
};

// The static tables, at physical addresses inside the image's .bss as in the kernel.
struct World {
    std::vector<u64> root = std::vector<u64>(PTES);
    std::vector<u64> l1 = std::vector<u64>(PTES);
    std::vector<u64> l0 = std::vector<u64>(PTES * IMAGE_L0_TABLES);
    std::vector<u64> tramp = std::vector<u64>(PTES);
    early::Image img{};
    early::Tables t{};
    EarlyResult out{};
    FakePhys phys;

    World(u64 load_pa, u64 size, u64 text_end, u64 rodata_end, u64 dtb_pa)
    {
        img = {load_pa, size, text_end, rodata_end};
        const u64 bss = load_pa + rodata_end + PAGE_SIZE;   // .data, then .bss.pagetables
        t = {root.data(), l1.data(), l0.data(), tramp.data(),
             bss, bss + PAGE_SIZE, bss + 2 * PAGE_SIZE};
        phys.dtb_pa = dtb_pa;
    }

    u64 run(u64 dtb_pa, bool clear = false) { return early::map(img, t, dtb_pa, &out, phys, clear); }

    // The table at a physical address, or null.
    const u64* table_at(u64 pa) const
    {
        if (pa == t.root_pa)
            return root.data();
        if (pa == t.image_l1_pa)
            return l1.data();
        if (pa >= t.image_l0_pa && pa < t.image_l0_pa + IMAGE_L0_TABLES * PAGE_SIZE &&
            (pa - t.image_l0_pa) % PAGE_SIZE == 0)
            return l0.data() + (pa - t.image_l0_pa) / 8;
        return nullptr;
    }

    struct Leaf {
        u64 pa;
        u64 perm;   // the leaf's low 8 bits
        int level;
    };

    // An Sv39 walk from satp, as the hardware does it; nullopt on a fault.
    std::optional<Leaf> walk(u64 va) const
    {
        if ((va >> 38) != 0 && (va >> 38) != (u64(1) << 26) - 1)
            return std::nullopt;                 // not sign-extended from bit 38
        if ((out.satp >> 60) != 8)
            return std::nullopt;
        const u64* table = table_at((out.satp & SATP_PPN_MASK) << 12);
        for (int level = 2; level >= 0 && table; level--) {
            const unsigned shift = 12 + 9 * unsigned(level);
            const u64 pte = table[(va >> shift) & 511];
            if ((pte & PTE_V) == 0 || ((pte & PTE_W) && !(pte & PTE_R)))
                return std::nullopt;
            if (pte & (PTE_R | PTE_X)) {
                const u64 span = u64(1) << shift;
                if (pte_pa(pte) & (span - 1))
                    return std::nullopt;         // misaligned superpage
                return Leaf{pte_pa(pte) + (va & (span - 1)), pte & 0xFF, level};
            }
            if (pte & (PTE_A | PTE_D | PTE_U))
                return std::nullopt;             // reserved in a non-leaf
            table = table_at(pte_pa(pte));
        }
        return std::nullopt;
    }

    unsigned root_entries_used() const
    {
        unsigned n = 0;
        for (u64 e : root)
            n += e != 0;
        return n;
    }
};

constexpr u64 QEMU_LOAD = 0x8020'0000;
constexpr u64 QEMU_DTB = 0x8FE0'0000;

// Every page of the image maps at KERNEL_LINK_BASE to its physical page with its permission.
void check_image(::kaos::ktest::Context& kt_, const World& w)
{
    for (u64 off = 0; off < w.img.size; off += PAGE_SIZE) {
        const auto leaf = w.walk(layout::KERNEL_LINK_BASE + off);
        const u64 want = off < w.img.text_end     ? PTE_KERN_RX
                         : off < w.img.rodata_end ? PTE_KERN_RO
                                                  : PTE_KERN_RW;
        CHECK_MSG(leaf.has_value(), msg("image page +" + hex(off) + " not mapped"));
        if (!leaf)
            continue;
        CHECK_MSG(leaf->pa == w.img.load_pa + off,
                  msg("image page +" + hex(off) + " maps to " + hex(leaf->pa)));
        CHECK_MSG(leaf->perm == want, msg("image page +" + hex(off) + " perm " + hex(leaf->perm) +
                                          ", want " + hex(want)));
        CHECK_MSG(leaf->level == 0, msg("image page +" + hex(off) + " is not a 4 KiB leaf"));
    }
    CHECK_MSG(!w.walk(layout::KERNEL_LINK_BASE + w.img.size).has_value(),
              "the page after the image is mapped");
}

}  // namespace

KTEST_CASE(early_map, qemu_load)
{
    // QEMU virt: 0x8020_0000, three text pages, one rodata, then data and 100 KiB of .bss.
    World w(QEMU_LOAD, 0x1E000, 0x3000, 0x4000, QEMU_DTB);
    REQUIRE(w.run(QEMU_DTB) == 0);
    check_image(kt_, w);

    CHECK(w.out.offset == layout::KERNEL_LINK_BASE - QEMU_LOAD);
    CHECK(w.out.satp == (SATP_MODE_SV39 | (w.t.root_pa >> 12)));
    CHECK(w.out.ident0 == 2);
    CHECK(w.out.ident1 == EARLY_IDENT_NONE);
    CHECK(w.root[2] == pte_leaf(u64(2) << 30, PTE_IDENT_RWX));
    CHECK(w.out.dtb_va == layout::KVA_EARLY + (QEMU_DTB - 0x8000'0000));
    CHECK(w.root[508] == pte_leaf(0x8000'0000, PTE_KERN_RO));
    CHECK(w.root[509] == pte_leaf(0xC000'0000, PTE_KERN_RO));
    CHECK(w.root[510] == pte_table(w.t.image_l1_pa));
    CHECK(w.root_entries_used() == 4);   // identity, the window's two, the image

    // The jump: the next instruction's PA is identity-mapped, executable.
    const auto id = w.walk(QEMU_LOAD + 0x40);
    CHECK(id.has_value() && id->pa == QEMU_LOAD + 0x40 && (id->perm & PTE_X) && !(id->perm & PTE_G));

    // The devicetree through the window, read-only, and the window's last byte.
    const auto dtb = w.walk(w.out.dtb_va);
    CHECK(dtb.has_value() && dtb->pa == QEMU_DTB && dtb->perm == PTE_KERN_RO && dtb->level == 2);
    const auto last = w.walk(layout::KVA_EARLY + 2 * GIGA - 1);
    CHECK(last.has_value() && last->pa == 0x8000'0000 + 2 * GIGA - 1);

    // Only one level-0 table is linked for a 120 KiB image.
    CHECK(w.l1[0] == pte_table(w.t.image_l0_pa));
    CHECK(w.l1[1] == 0);
}

KTEST_CASE(early_map, straddles_gigabyte)
{
    // An image across 3 GiB: two identity gigapages.
    const u64 load = 0xC000'0000 - 0x10000;
    World w(load, 0x40000, 0x8000, 0xC000, 0x1'0000'0000);
    REQUIRE(w.run(0x1'0000'0000) == 0);
    check_image(kt_, w);
    CHECK(w.out.ident0 == 2);
    CHECK(w.out.ident1 == 3);
    CHECK(w.root[2] == pte_leaf(u64(2) << 30, PTE_IDENT_RWX));
    CHECK(w.root[3] == pte_leaf(u64(3) << 30, PTE_IDENT_RWX));
    CHECK(w.walk(load).has_value() && w.walk(load + 0x3FFFF)->pa == load + 0x3FFFF);
}

KTEST_CASE(early_map, boards)
{
    // LLD-01.1 §4.9: the Orange Pi RV2 and the BPI-SM10.
    struct Case {
        u64 load, dtb;
        u64 ident, window;
    } cases[] = {
        {0x0040'0000, 0x0400'0000, 0, 0},
        {0x1'0040'0000, 0x1'0400'0000, 4, 0x1'0000'0000},
    };
    for (const Case& c : cases) {
        World w(c.load, 0x80000, 0x40000, 0x60000, c.dtb);
        REQUIRE(w.run(c.dtb) == 0);
        check_image(kt_, w);
        CHECK(w.out.ident0 == c.ident && w.out.ident1 == EARLY_IDENT_NONE);
        CHECK(w.root[508] == pte_leaf(c.window, PTE_KERN_RO));
        CHECK(w.walk(w.out.dtb_va).has_value() && w.walk(w.out.dtb_va)->pa == c.dtb);
    }
}

KTEST_CASE(early_map, largest_image)
{
    // 32 MiB: sixteen level-0 tables, all used, the last page RW.
    World w(QEMU_LOAD, layout::KERNEL_IMAGE_MAX, 0x80'0000, 0x100'0000, QEMU_DTB);
    REQUIRE(w.run(QEMU_DTB) == 0);
    check_image(kt_, w);
    for (u32 k = 0; k < IMAGE_L0_TABLES; k++)
        CHECK_MSG(w.l1[k] == pte_table(w.t.image_l0_pa + k * PAGE_SIZE), msg("l1[" + std::to_string(k) + "]"));
    CHECK(w.l1[IMAGE_L0_TABLES] == 0);
}

KTEST_CASE(early_map, errors_at_boundaries)
{
    // E2: one page over KERNEL_IMAGE_MAX.
    World big(QEMU_LOAD, layout::KERNEL_IMAGE_MAX + PAGE_SIZE, 0x1000, 0x2000, QEMU_DTB);
    CHECK(big.run(QEMU_DTB) == EARLY_E2_IMAGE_SIZE);
    CHECK(big.root_entries_used() == 0);   // nothing written on failure

    // E4: the image's last byte at the identity limit's last byte passes; one page more fails.
    const u64 size = 0x10000;
    World edge(layout::IDENT_PA_LIMIT - size, size, 0x1000, 0x2000, QEMU_DTB);
    CHECK(edge.run(QEMU_DTB) == 0);
    CHECK(edge.out.ident0 == 255);
    World high(layout::IDENT_PA_LIMIT - size + PAGE_SIZE, size, 0x1000, 0x2000, QEMU_DTB);
    CHECK(high.run(QEMU_DTB) == EARLY_E4_IMAGE_HIGH);
    World wrap(~u64(0) - 0xFFF, size, 0x1000, 0x2000, QEMU_DTB);   // load_pa + size wraps
    CHECK(wrap.run(QEMU_DTB) == EARLY_E4_IMAGE_HIGH);
    // E2 is checked before E4.
    World both(layout::IDENT_PA_LIMIT, layout::KERNEL_IMAGE_MAX + PAGE_SIZE, 0x1000, 0x2000, QEMU_DTB);
    CHECK(both.run(QEMU_DTB) == EARLY_E2_IMAGE_SIZE);

    // E3: null, misaligned, at the limit, or no magic. The last 8-aligned address below the
    // limit passes.
    World w(QEMU_LOAD, 0x10000, 0x1000, 0x2000, 0);
    for (u64 bad : {u64(0), QEMU_DTB + 4, layout::IDENT_PA_LIMIT, layout::IDENT_PA_LIMIT + 8}) {
        w.phys.dtb_pa = bad;
        CHECK_MSG(w.run(bad) == EARLY_E3_DEVICETREE, msg("dtb_pa " + hex(bad) + " accepted"));
    }
    w.phys.dtb_pa = QEMU_DTB;
    w.phys.magic = 0xedfe0dd0;   // the magic read little-endian
    CHECK(w.run(QEMU_DTB) == EARLY_E3_DEVICETREE);
    w.phys.magic = early::DTB_MAGIC;
    w.phys.dtb_pa = layout::IDENT_PA_LIMIT - 8;
    CHECK(w.run(layout::IDENT_PA_LIMIT - 8) == 0);
    CHECK(w.out.dtb_va == layout::KVA_EARLY + GIGA - 8);
}

KTEST_CASE(early_map, debug_clear)
{
    // Debug builds clear the tables before filling them; stale entries go.
    World w(QEMU_LOAD, 0x10000, 0x1000, 0x2000, QEMU_DTB);
    w.root[100] = 0xDEAD;
    w.l1[300] = 0xBEEF;
    w.l0[PTES * 15 + 7] = 0xF00D;
    w.tramp[3] = 0x1;
    REQUIRE(w.run(QEMU_DTB, true) == 0);
    CHECK(w.root[100] == 0 && w.l1[300] == 0 && w.l0[PTES * 15 + 7] == 0 && w.tramp[3] == 0);
    check_image(kt_, w);
}
