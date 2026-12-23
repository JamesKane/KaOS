// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel's permanent tables (LLD-01.5 §4.2, §4.8; LLD-01.1 §2.2) over fake physical memory:
// the direct map's ranges (RAM minus no-map, aligned), the direct map itself under Sv39 and Sv48
// with the largest leaves that fit, every page translating to its own frame, nothing else mapped;
// an exact table image for a small map; conflicts, the seal, and running out of table frames.
// KAOS_KTABLES_FLAW_UNALIGNED_LEAF builds the control: leaves sized by the virtual address alone.
#include <cstring>
#include <kaos/ktest/ktest.hpp>
#include <map>
#include <memory>
#include <sv/ktables.hpp>

using namespace kaos::crucible;
using namespace kaos::crucible::sv;

namespace {

// Table frames live above any RAM the tests map, at made-up physical addresses.
struct FakePhys {
	std::map<u64, std::unique_ptr<u64[]>> frames;
	u64 next = u64{1} << 43;
	long fail_after = -1;
	u64* table(u64 pa) { return frames.at(pa).get(); }
	u64 take_table()
	{
		if (fail_after == 0) {
			return 0;
		}
		if (fail_after > 0) {
			fail_after--;
		}
		const u64 pa = next;
		next += PAGE_SIZE;
		frames[pa] = std::make_unique<u64[]>(kPtes); // zeroed
		return pa;
	}
};
static_assert(KernelPhys<FakePhys>);

// A kernel root for `levels`; under Sv48 the L3 root's entry 511 is the Sv39-shaped root.
KRoot make_root(FakePhys& ph, u8 levels)
{
	const u64 r39 = ph.take_table();
	if (levels == 3) {
		return {r39, 3};
	}
	const u64 r48 = ph.take_table();
	ph.table(r48)[511] = pte_table(r39);
	return {r48, 4};
}

u64 dmap_base(u8 levels)
{
	return levels == 4 ? layout::DMAP_BASE_SV48 : layout::DMAP_BASE_SV39;
}

// Maps the direct map for `ram` minus `nomap` and checks every page of [lo, hi) at `stride`:
// nullptr, or what was wrong. ktest's checks live in the cases, so this one reports.
const char* check_dmap(u8 levels, const PaRange* ram, u32 n_ram, const PaRange* nomap, u32 n_nomap,
                       u64 lo, u64 hi, u64 stride, u32& leaves_1g)
{
	FakePhys ph;
	const KRoot r = make_root(ph, levels);
	PaRange dm[16];
	u32 n = 16;
	if (!dmap_ranges(ram, n_ram, nomap, n_nomap, dm, n)) {
		return "dmap_ranges failed";
	}
	const u64 pa_base = lo & ~(GIGA - 1);
	for (u32 i = 0; i < n; i++) {
		if (kmap(r, ph, dmap_base(levels) + (dm[i].base - pa_base), dm[i].base, dm[i].size,
		         PTE_KERN_RW) != KStatus::ok) {
			return "kmap failed";
		}
	}
	leaves_1g = 0;
	for (u64 pa = lo; pa < hi; pa += stride) {
		bool in = false;
		for (u32 i = 0; i < n; i++) {
			in |= pa >= dm[i].base && pa < dm[i].base + dm[i].size;
		}
		const KTranslation t = ktranslate(r, ph, dmap_base(levels) + (pa - pa_base));
		if (!in) {
			if (t.ok) {
				return "a page outside the direct map's ranges is mapped";
			}
			continue;
		}
		if (!t.ok) {
			return "a direct-map page is not mapped";
		}
		if (t.pa != pa) {
			return "a direct-map page translated to the wrong frame";
		}
		if ((t.pte & 0xFF) != PTE_KERN_RW) {
			return "a direct-map leaf has the wrong bits";
		}
		if (t.level == 2 && (pa & (GIGA - 1)) == 0) {
			leaves_1g++;
		}
	}
	return nullptr;
}

} // namespace

KTEST_CASE(ktables, dmap_ranges)
{
	const PaRange ram[] = {{0x1'0000'0000, 0x8000'0000},
	                       {0x8000'0800, 0x1000'0000 - 0x800}}; // unsorted, ragged start
	const PaRange nomap[] = {{0x8000'0000, 0x6'0000}, {0x1'2000'0100, 0x10}};
	PaRange out[8];
	u32 n = 8;
	REQUIRE(dmap_ranges(ram, 2, nomap, 2, out, n));
	REQUIRE(n == 3);
	CHECK(out[0].base == 0x8006'0000 &&
	      out[0].size == 0x1000'0000 - 0x6'0000); // inward, then past the no-map
	CHECK(out[1].base == 0x1'0000'0000 && out[1].size == 0x2000'0000); // up to the no-map's page
	CHECK(out[2].base == 0x1'2000'1000 && out[2].base + out[2].size == 0x1'8000'0000);
	const PaRange touch[] = {{0x4000'0000, 0x1000'0000}, {0x5000'0000, 0x1000'0000}};
	n = 8;
	REQUIRE(dmap_ranges(touch, 2, nullptr, 0, out, n));
	CHECK(n == 1 && out[0].size == 0x2000'0000); // merged
	n = 1;
	CHECK(!dmap_ranges(ram, 2, nomap, 2, out, n)); // too small
}

KTEST_CASE(ktables, dmap_sv39)
{
	// QEMU virt at 3 GiB: RAM from 0x8000_0000, OpenSBI's no-map at the bottom.
	const PaRange ram[] = {{0x8000'0000, 0xC000'0000}};
	const PaRange nomap[] = {{0x8000'0000, 0x6'0000}};
	u32 g1 = 0;
	const char* why = check_dmap(3, ram, 1, nomap, 1, 0x7FFF'0000, 0x1'4000'2000, 0x1'0000, g1);
	CHECK_MSG(why == nullptr, why);
	CHECK(g1 == 2); // the second and third gigabytes are whole
}

KTEST_CASE(ktables, dmap_sv48)
{
	const PaRange ram[] = {{0x8000'0000, 0x1'0000'0000}, {0x10'0000'0000, 0x4000'3000}};
	u32 g1 = 0;
	const char* why = check_dmap(4, ram, 2, nullptr, 0, 0x8000'0000, 0x1'8000'0000, 0x4'0000, g1);
	CHECK_MSG(why == nullptr, why);
	CHECK(g1 == 4);
	why = check_dmap(4, ram, 2, nullptr, 0, 0x10'0000'0000, 0x10'4000'4000, 0x1000, g1);
	CHECK_MSG(why == nullptr, why);
	CHECK(g1 == 1);
}

KTEST_CASE(ktables, sv48_regions)
{
	// The Sv48 direct map spans L3 509-511; everything else lives under 511, the Sv39 root.
	FakePhys ph;
	const KRoot r = make_root(ph, 4);
	REQUIRE(kmap(r, ph, layout::DMAP_BASE_SV48, 0x8000'0000, GIGA, PTE_KERN_RW) == KStatus::ok);
	REQUIRE(kmap(r, ph, layout::DMAP_END + 1 - GIGA, 0x1'0000'0000, GIGA, PTE_KERN_RW) ==
	        KStatus::ok);
	REQUIRE(kmap(r, ph, layout::KVA_FRAMES, 0x9000'0000, PAGE_SIZE, PTE_KERN_RW) == KStatus::ok);
	const u64* l3 = ph.table(r.root_pa);
	CHECK(is_valid(l3[509]) && !is_valid(l3[510]) && is_valid(l3[511]));
	const u64* l2 = ph.table(pte_pa(l3[511]));
	CHECK(is_leaf(l2[383]) && pte_pa(l2[383]) == 0x1'0000'0000); // the map's last GiB is Sv39's 383
	CHECK(is_valid(l2[layout::root_index(layout::KVA_FRAMES)]));
}

KTEST_CASE(ktables, table_image)
{
	// Three pages at KVA_FRAMES: a level-1 and a level-0 table, three leaves, nothing else.
	FakePhys ph;
	const KRoot r = make_root(ph, 3);
	REQUIRE(kmap(r, ph, layout::KVA_FRAMES, 0x8040'0000, 3 * PAGE_SIZE, PTE_KERN_RW, 1) ==
	        KStatus::ok);
	CHECK(ph.frames.size() == 3);
	const u64* root = ph.table(r.root_pa);
	for (u32 i = 0; i < kPtes; i++) {
		CHECK(is_valid(root[i]) == (i == 384));
	}
	CHECK((root[384] & 0x3FF) == PTE_V);
	const u64* l1 = ph.table(pte_pa(root[384]));
	CHECK((l1[0] & 0x3FF) == PTE_V && l1[1] == 0);
	const u64* l0 = ph.table(pte_pa(l1[0]));
	for (u32 i = 0; i < 3; i++) {
		CHECK(l0[i] == pte_leaf(0x8040'0000 + i * PAGE_SIZE, PTE_KERN_RW));
	}
	CHECK(l0[3] == 0);
}

KTEST_CASE(ktables, unaligned_pa)
{
	// A virtual address aligned for a 2 MiB leaf over a frame that is not: 4 KiB leaves only.
	FakePhys ph;
	const KRoot r = make_root(ph, 3);
	const u64 va = layout::KVA_FRAMES, pa = 0x8020'1000, len = 4 * MEGA;
	REQUIRE(kmap(r, ph, va, pa, len, PTE_KERN_RW) == KStatus::ok);
	for (u64 off = 0; off < len; off += PAGE_SIZE) {
		const KTranslation t = ktranslate(r, ph, va + off);
		REQUIRE(t.ok);
		CHECK_MSG(t.pa == pa + off && t.level == 0,
		          "a direct-map page translated to the wrong frame");
	}
}

KTEST_CASE(ktables, conflicts_seal_and_frames)
{
	FakePhys ph;
	KRoot r = make_root(ph, 3);
	CHECK(kmap(r, ph, layout::KVA_FRAMES + 1, 0, PAGE_SIZE, PTE_KERN_RW) == KStatus::bad_range);
	CHECK(kmap(r, ph, layout::DMAP_BASE_SV39, 0x8000'0000, GIGA, PTE_KERN_RW) == KStatus::ok);
	CHECK(kmap(r, ph, layout::DMAP_BASE_SV39, 0x8000'0000, GIGA, PTE_KERN_RW) == KStatus::conflict);
	CHECK(kmap(r, ph, layout::DMAP_BASE_SV39 + MEGA, 0x8020'0000, PAGE_SIZE, PTE_KERN_RW) ==
	      KStatus::conflict); // under a leaf
	REQUIRE(klink(r, ph, layout::KVA_PERCORE, 1) == KStatus::ok);
	r.sealed = true;
	CHECK(kmap(r, ph, layout::KVA_PERCORE, 0x9000'0000, PAGE_SIZE, PTE_KERN_RW) ==
	      KStatus::ok); // below a fixed entry
	CHECK(kmap(r, ph, layout::KVA_RESERVED, 0x9000'0000, PAGE_SIZE, PTE_KERN_RW) ==
	      KStatus::sealed);
	CHECK(kmap(r, ph, layout::KVA_RESERVED, 0x8000'0000, GIGA, PTE_KERN_RW) ==
	      KStatus::sealed); // a root leaf
	r.sealed = false;
	ph.fail_after = 1; // the level-1 table, then no level-0 table
	CHECK(kmap(r, ph, layout::KVA_RESERVED, 0x9000'0000, PAGE_SIZE, PTE_KERN_RW) ==
	      KStatus::no_memory);
}

// LLD-01.5 §5.2: 2 MiB out of the direct map and back. The rest of its gigabyte stays as it was,
// split or not; a root leaf that user roots have a copy of is not split.
KTEST_CASE(ktables, dmap_block)
{
	for (const u8 levels : {u8{3}, u8{4}}) {
		FakePhys ph;
		KRoot r = make_root(ph, levels);
		const u64 va = dmap_base(levels), pa = 0x8000'0000, hole = 5 * MEGA;
		REQUIRE(kmap(r, ph, va, pa, 2 * GIGA, PTE_KERN_RW) == KStatus::ok);
		CHECK(ktranslate(r, ph, va).level == 2);
		CHECK(dmap_remove_block(r, ph, va + PAGE_SIZE) == KStatus::bad_range);
		CHECK(dmap_remove_block(r, ph, va + 2 * GIGA) == KStatus::conflict); // nothing there
		if (levels == 3) {
			r.sealed = true;
			CHECK(dmap_remove_block(r, ph, va + hole) == KStatus::sealed);
			r.sealed = false; // as boot could still do
		}
		ph.fail_after = 0;
		CHECK(dmap_remove_block(r, ph, va + hole) == KStatus::no_memory);
		CHECK(ktranslate(r, ph, va + hole).level == 2);
		ph.fail_after = 1; // one table for the split
		REQUIRE(dmap_remove_block(r, ph, va + hole) == KStatus::ok);
		REQUIRE(dmap_remove_block(r, ph, va + hole + MEGA) == KStatus::ok); // needs none
		CHECK(dmap_remove_block(r, ph, va + hole) == KStatus::conflict);
		for (u64 at = 0; at < 2 * GIGA; at += MEGA) {
			const KTranslation t = ktranslate(r, ph, va + at + PAGE_SIZE);
			CHECK(t.ok == (at != hole && at != hole + MEGA));
			CHECK_MSG(!t.ok || (t.pa == pa + at + PAGE_SIZE && t.level == (at < GIGA ? 1 : 2) &&
			                    (t.pte & ~PTE_PPN_MASK) == PTE_KERN_RW),
			          "a split leaf leads elsewhere");
		}
		r.sealed = true; // below the root it may go on
		CHECK(dmap_restore_block(r, ph, va + hole, pa + hole, PTE_KERN_RW) == KStatus::ok);
		CHECK(dmap_restore_block(r, ph, va + hole, pa + hole, PTE_KERN_RW) == KStatus::conflict);
		CHECK(ktranslate(r, ph, va + hole).pa == pa + hole &&
		      ktranslate(r, ph, va + hole).level == 1);
		CHECK(dmap_remove_block(r, ph, va + hole) == KStatus::ok);
	}
	// In smaller leaves, the kernel's or a fringe's.
	FakePhys ph;
	const KRoot r = make_root(ph, 3);
	REQUIRE(kmap(r, ph, dmap_base(3), 0x8000'0000, 4 * PAGE_SIZE, PTE_KERN_RW) == KStatus::ok);
	CHECK(dmap_remove_block(r, ph, dmap_base(3)) == KStatus::conflict);
}
