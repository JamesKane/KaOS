// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// User address spaces and ASIDs on Crucible-Host (LLD-01.5 §8; LLD-01.8 T2-T5, D-23): the real
// sv:: table code and core::mm::Tlb over the machine's fake RAM, where the hardware model's walker
// reads the same bytes, so every table the code writes is checked against an independent walk.
//
//   sv_encode         §2.3 bit for bit             control: NC and IO swapped
//   sv_walk_golden    table bytes, Sv39 and Sv48   control: level k indexed by 9(k+1)
//   sv_large_split    2 MiB leaves, splits         control: 2 MiB leaves on unaligned PAs
//   sv_upper_half     the kernel's entries copied  control: entry 511 not copied
//   unmap_gather      steps, T2, T3, table unlink
//   asid_rollover     widths 2 and 4               controls: no reservation; no rollover flush
//                                                  and no join fence
//   kept_twice        a number kept over two       control: kept on one core only
//   t5_kernel         a kernel change needs a global flush (the check detects a per-ASID one)
//   flush_mode, spurious
//   tlb_checks        10^5 random operations, T1-T5; `tlb_controls` breaks one rule for each check
#include "../support/host_test.hpp"

#include <cstring>
#include <functional>
#include <kaos/sync/native_world.hpp>
#include <map>
#include <mm/tlb.hpp>
#include <random>
#include <set>
#include <string>
#include <sv/space.hpp>
#include <vector>

using namespace kaos::crucible;
using kaos::crucible::host::HostMachine;
using kaos::crucible::host::MachineBuilder;
using kaos::crucible::host::Paging;
using kaos::crucible::host::PhysAddr;
using kaos::crucible::host::Walk;
using kaos::crucible::host::walk;
namespace mm = kaos::core::mm;

namespace {

constexpr PhysAddr kRam = 0x8000'0000;

struct HostPhys {
	HostMachine& m;
	u64* table(u64 pa) { return reinterpret_cast<u64*>(m.phys(pa, 4096)); }
	u64 take_table() { return 0; }
};

// Table frames from the top 64 MiB of RAM; data frames are below. Frees reach the machine (T1, T3).
struct HostTables {
	explicit HostTables(HostMachine& mm_) : m(mm_) {}
	HostMachine& m;
	PhysAddr next = kRam + (192ull << 20);
	std::vector<PhysAddr> free;
	long refuse_after = -1;
	u64 taken = 0, given = 0;
	u64 take(u32)
	{
		if (refuse_after == 0) {
			return 0;
		}
		if (refuse_after > 0) {
			refuse_after--;
		}
		PhysAddr p;
		if (!free.empty()) {
			p = free.back();
			free.pop_back();
		} else {
			p = next;
			next += 4096;
		}
		std::memset(m.phys(p, 4096), 0, 4096);
		m.note_frame_alloc(p >> 12);
		taken++;
		return p;
	}
	void give(u32, u64 pa)
	{
		m.note_frame_free(pa >> 12);
		free.push_back(pa);
		given++;
	}
};
static_assert(sv::TableAlloc<HostTables> && sv::TablePhys<HostPhys>);

// A kernel root shaped like the kernel's: a 1 GiB direct-map leaf, the image's first pages, under
// Sv39 or Sv48 (where entry 511 holds the Sv39-shaped L2, LLD-01.1 §4.4).
struct KernelRootPhys {
	HostMachine& m;
	HostTables& t;
	u64* table(u64 pa) { return reinterpret_cast<u64*>(m.phys(pa, 4096)); }
	u64 take_table() { return t.take(0); }
};
sv::KRoot make_kernel_root(HostMachine& m, HostTables& t, u8 levels)
{
	KernelRootPhys ph{m, t};
	sv::KRoot r{t.take(0), levels, false};
	const u64 dmap = levels == 4 ? layout::DMAP_BASE_SV48 : layout::DMAP_BASE_SV39;
	(void)sv::kmap(r, ph, dmap, kRam, GIGA, PTE_KERN_RW, 2);
	(void)sv::kmap(r, ph, layout::KERNEL_LINK_BASE, kRam + (2 << 20), 4 * PAGE_SIZE, PTE_KERN_RX,
	               0);
	return r;
}

Paging paging_of(u8 levels)
{
	return levels == 4 ? Paging::sv48 : Paging::sv39;
}

// The platform of core::mm::Tlb on the machine. One host thread runs every core, so a core that
// waits for answers runs its targets' `answer_remote` itself, as their IPIs would.
struct HostTlbPlatform {
	using W = kaos::sync::NativeWorld;
	static constexpr u32 ASID_BITS_MAX = 16;
	explicit HostTlbPlatform(HostMachine& mm_) : m(mm_) {}
	HostMachine& m;
	mm::CoreTlb tlbs[8] = {};
	mm::ShootReq reqs[8] = {};
	std::function<void()> answer; // the Tlb's answer_remote
	u64 kernel_root = 0;
	bool answering = false;
	const std::vector<u64>* leaf_only = nullptr; // T3's control: these addresses for a whole ASID
	bool kernel_by_asid = false;                 // T5's control
	u64 started_mask = 1;
	// asid_rollover's second control: neither the rollover's flush of the other cores nor the
	// join fence. Either alone keeps T4 (a new number clears `cores`, so every core that loads
	// it fences it first); without both, a core runs a number over the last generation's entries.
	bool remote_flush = true;
	u32 self() { return m.current_core(); }
	mm::CoreTlb& core_tlb(u32 i) { return tlbs[i]; }
	mm::ShootReq& req(u32 i) { return reqs[i]; }
	u64 started() { return started_mask; }
	u64 leave_root()
	{
		m.switch_space(kernel_root, mm::ASID_KERNEL);
		return kernel_root;
	}
	void switch_space(u64 root, u16 asid, bool join)
	{
		m.switch_space(root, asid);
		if (join && remote_flush) {
			m.sfence(asid, std::nullopt);
		}
	}
	void tlb_flush(u16 asid, const u64* va, u32 n, bool all)
	{
		if (all && leaf_only != nullptr) {
			for (u64 v : *leaf_only) {
				m.sfence(asid, v);
			}
			return;
		}
		if (all) {
			m.sfence(asid, std::nullopt);
			return;
		}
		for (u32 i = 0; i < n; i++) {
			m.sfence(asid, va[i]);
		}
	}
	void tlb_flush_global(const u64* va, u32 n, bool all)
	{
		if (kernel_by_asid) {
			m.sfence(m.core(self()).asid, std::nullopt);
			return;
		}
		if (all) {
			m.sfence(std::nullopt, std::nullopt);
			return;
		}
		for (u32 i = 0; i < n; i++) {
			m.sfence(std::nullopt, va[i]);
		}
	}
	void tlb_flush_all()
	{
		if (!answering || remote_flush) {
			m.sfence(std::nullopt, std::nullopt);
		}
	}
	void icache_sync_local() {}
	void lock() {}
	void unlock() {}
	void send_ipi(u64, bool) {}
	u64 wait_begin() { return 0; }
	void wait_step(u64, u64 targets)
	{
		for (u64 t = targets; t != 0; t &= t - 1) {
			m.on_core(u32(__builtin_ctzll(t)), [&] {
				answering = true;
				answer();
				answering = false;
			});
		}
	}
	void answered(u32) {}
};

struct HostTlb : mm::Tlb<HostTlbPlatform> {
	explicit HostTlb(HostTlbPlatform& p) : Tlb(p)
	{
		p.answer = [this] { answer_remote(); };
	}
};

void start_cores(HostMachine& m, HostTlbPlatform& p, u32 n)
{
	(void)m.boot();
	m.on_core(0, [&] {
		for (u32 c = 1; c < n; c++) {
			(void)m.start_core(c, [](std::uint32_t) {});
		}
	});
	p.started_mask = (u64(1) << n) - 1;
}

const char* keep(std::string s)
{
	static std::vector<std::unique_ptr<std::string>> kept;
	kept.push_back(std::make_unique<std::string>(std::move(s)));
	return kept.back()->c_str();
}

} // namespace

// ---- §2.3 ---------------------------------------------------------------------------------------

KTEST_CASE(sv, encode)
{
	using sv::Attr;
	using sv::encode;
	const u64 V = PTE_V, R = PTE_R, W = PTE_W, X = PTE_X, U = PTE_U, G = PTE_G, A = PTE_A,
	          D = PTE_D;
	CHECK(encode(sv::ProtR, Attr::Cached, true, true).bits == (V | R | U | A));
	CHECK(encode(sv::ProtW, Attr::Cached, true, true).bits ==
	      (V | R | W | U | A | D));                                             // W implies R
	CHECK(encode(sv::ProtX, Attr::Cached, true, true).bits == (V | X | U | A)); // execute-only
	CHECK(encode(sv::ProtR | sv::ProtX, Attr::Cached, false, true).bits == (V | R | X | G | A));
	CHECK(encode(sv::ProtR, Attr::WriteCombine, true, true).bits ==
	      (V | R | U | A | (u64(1) << 61)));
	CHECK(encode(sv::ProtR, Attr::Uncached, true, true).bits == (V | R | U | A | (u64(1) << 61)));
	CHECK(encode(sv::ProtR, Attr::Device, true, true).bits == (V | R | U | A | (u64(2) << 61)));
	CHECK(encode(sv::ProtR, Attr::Device, true, false).bits == (V | R | U | A));
	CHECK(encode(sv::ProtR, Attr::WriteCombine, true, false).st == sv::Status::unsupported);
	CHECK(encode(sv::ProtR, Attr::Uncached, true, false).st == sv::Status::unsupported);
	CHECK(encode(0, Attr::Cached, true, true).st == sv::Status::invalid);
	for (u8 p = 1; p < 8; p++) {
		for (Attr a : {Attr::Cached, Attr::WriteCombine, Attr::Uncached, Attr::Device}) {
			const auto e = encode(p, a, true, true);
			CHECK((e.bits & sv::PTE_RESERVED_MASK) == 0 && (e.bits & sv::PTE_N) == 0);
			CHECK(!(e.bits & PTE_W) || (e.bits & PTE_R));
			CHECK(!(e.bits & PTE_G));
		}
	}
}

// ---- §4.2, §4.3: golden tables ---------------------------------------------------------------

namespace {

// Maps the script, then checks chosen table bytes against hand-computed indexes, and every
// mapped page against the hardware model's walk.
const char* golden(HostMachine& m, u8 levels)
{
	HostTables tabs{m};
	HostPhys ph{m};
	const sv::KRoot k = make_kernel_root(m, tabs, levels);
	sv::Space s{};
	if (sv::space_init(s, ph, tabs, k, 7) != sv::Status::ok) {
		return "space_init";
	}
	const u64 top = levels == 4 ? 0x80'0000'0000ull : 0; // Sv48: L3 index 1
	struct Run {
		u64 va, pa, len;
		u8 prot;
	} const runs[] = {
	    {top + 0x1'0000, kRam + 0x10'0000, 0x3000, sv::ProtR | sv::ProtX},     // 4 KiB leaves
	    {top + 0x40'0000, kRam + 0x40'0000, 0x20'0000, sv::ProtR | sv::ProtW}, // one 2 MiB leaf
	    {top + 0x4000'0000 + 0x5000, kRam + 0x80'0000, 0x1000, sv::ProtR},     // L2 index 1
	};
	for (const Run& r : runs) {
		if (sv::map(s, ph, tabs, r.va, r.pa, r.len, r.prot, sv::Attr::Cached, 0, false) !=
		    sv::Status::ok) {
			return "map";
		}
	}
	const u64 bits_rx = PTE_V | PTE_R | PTE_X | PTE_U | PTE_A;
	const u64 bits_rw = PTE_V | PTE_R | PTE_W | PTE_U | PTE_A | PTE_D;
	// The walk by hand: root, then (Sv48) L3 index 1, L2 index 0, L1 index 0 / 2, L0 index 0x10.
	u64* root = ph.table(s.root_pa);
	u64 l2 = s.root_pa;
	if (levels == 4) {
		if (!(root[1] & PTE_V) || (root[1] & 0xE)) {
			return "L3[1] not a table";
		}
		if (root[0] != 0) {
			return "L3[0] set";
		}
		l2 = pte_pa(root[1]);
	}
	const u64* L2 = ph.table(l2);
	if (!(L2[0] & PTE_V) || (L2[0] & 0xFE)) {
		return "L2[0] not a bare table pointer";
	}
	if (!(L2[1] & PTE_V) || (L2[1] & 0xFE)) {
		return "L2[1] not a bare table pointer";
	}
	const u64* L1 = ph.table(pte_pa(L2[0]));
	if (L1[2] != ((kRam + 0x40'0000) >> 12 << 10 | bits_rw)) {
		return "L1[2] is not the 2 MiB leaf";
	}
	if (L1[1] != 0 || L1[3] != 0) {
		return "L1 neighbours set";
	}
	const u64* L0 = ph.table(pte_pa(L1[0]));
	for (u32 i = 0; i < 3; i++) {
		if (L0[0x10 + i] != ((kRam + 0x10'0000 + u64{i} * 0x1000) >> 12 << 10 | bits_rx)) {
			return "L0[0x10+i]";
		}
	}
	if (L0[0x0f] != 0 || L0[0x13] != 0) {
		return "L0 neighbours set";
	}
	const u64* L1b = ph.table(pte_pa(L2[1]));
	const u64* L0b = ph.table(pte_pa(L1b[0]));
	if (L0b[5] != ((kRam + 0x80'0000) >> 12 << 10 | (PTE_V | PTE_R | PTE_U | PTE_A))) {
		return "L0b[5]";
	}
	if (s.tables != (levels == 4 ? 6u : 5u) || s.leaves != 5) {
		return "tables/leaves counts";
	}
	// Every page: sv::translate and the hardware model agree.
	auto rd = [&](PhysAddr pa, std::uint64_t& v) { return m.read_phys64(pa, v); };
	for (const Run& r : runs) {
		for (u64 off = 0; off < r.len; off += 0x1000) {
			const sv::Translation t = sv::translate(s, ph, r.va + off);
			const Walk w = walk(rd, paging_of(levels), s.root_pa, r.va + off);
			if (!t.ok || !w.ok || t.pa != r.pa + off || w.pa != r.pa + off) {
				return "translate vs the hardware walk";
			}
		}
	}
	if (sv::translate(s, ph, top + 0x2'0000).ok) {
		return "an unmapped page translates";
	}
	return nullptr;
}

} // namespace

KAOS_HOST_TEST(sv, walk_golden_sv39, MachineBuilder::qemu_virt().cores(1))
{
	const char* why = golden(m, 3);
	CHECK_MSG(why == nullptr, why ? keep(std::string("sv39 golden: ") + why) : "");
}

KAOS_HOST_TEST(sv, walk_golden_sv48, MachineBuilder::qemu_virt().cores(1).paging(Paging::sv48))
{
	const char* why = golden(m, 4);
	CHECK_MSG(why == nullptr, why ? keep(std::string("sv48 golden: ") + why) : "");
}

// ---- §4.3: large leaves and splits --------------------------------------------------------------

KAOS_HOST_TEST(sv, large_split, MachineBuilder::qemu_virt().cores(1))
{
	HostTables tabs{m};
	HostPhys ph{m};
	const sv::KRoot k = make_kernel_root(m, tabs, 3);
	sv::Space s{};
	REQUIRE(sv::space_init(s, ph, tabs, k, 1) == sv::Status::ok);
	// Aligned: two 2 MiB leaves. PA aligned to 4 KiB only: 4 KiB leaves, each to its own frame.
	REQUIRE(sv::map(s, ph, tabs, 0x20'0000, kRam + 0x20'0000, 0x40'0000, sv::ProtR | sv::ProtW,
	                sv::Attr::Cached, 0, false) == sv::Status::ok);
	CHECK(s.leaves == 2);
	CHECK(sv::translate(s, ph, 0x20'0000).level == 1);
	REQUIRE(sv::map(s, ph, tabs, 0x80'0000, kRam + 0x81'1000, 0x20'0000, sv::ProtR,
	                sv::Attr::Cached, 0, false) == sv::Status::ok);
	auto rd = [&](PhysAddr pa, std::uint64_t& v) { return m.read_phys64(pa, v); };
	for (u64 off = 0; off < 0x20'0000; off += 0x1000) { // as the hardware walks it
		const Walk w = walk(rd, Paging::sv39, s.root_pa, 0x80'0000 + off);
		const bool good = w.ok && w.pa == kRam + 0x81'1000 + off;
		CHECK_MSG(good, "an unaligned run mapped to the wrong frame");
		if (!good) {
			break;
		}
	}
	CHECK(sv::translate(s, ph, 0x80'0000).level == 0);
	// MAP_NO_LARGE.
	REQUIRE(sv::map(s, ph, tabs, 0xC0'0000, kRam + 0xC0'0000, 0x20'0000, sv::ProtR,
	                sv::Attr::Cached, sv::MAP_NO_LARGE, false) == sv::Status::ok);
	CHECK(sv::translate(s, ph, 0xC0'0000).level == 0);
	// A conflict maps nothing.
	const u64 leaves = s.leaves;
	CHECK(sv::map(s, ph, tabs, 0x1F'F000, kRam, 0x2000, sv::ProtR, sv::Attr::Cached, 0, false) ==
	      sv::Status::conflict);
	CHECK(s.leaves == leaves);
	CHECK(!sv::translate(s, ph, 0x1F'F000).ok);

	// A partial unmap splits the first 2 MiB leaf: 511 4 KiB leaves stay, same frames, same bits.
	const u64 tables = s.tables;
	sv::Gather g;
	const sv::StepResult r = sv::unmap(s, ph, tabs, 0x20'1000, 0x1000, g);
	CHECK(r.st == sv::Status::ok && r.next == 0x20'2000);
	CHECK(s.tables == tables + 1);
	CHECK(g.n == 1 && g.va[0] == 0x20'1000 && g.n_leaf_frames == 1 &&
	      g.leaf_frames[0] == kRam + 0x20'1000);
	CHECK(!sv::translate(s, ph, 0x20'1000).ok);
	for (u64 off : {0x0ull, 0x2000ull, 0x1F'F000ull}) {
		const sv::Translation t = sv::translate(s, ph, 0x20'0000 + off);
		CHECK(t.ok && t.level == 0 && t.pa == kRam + 0x20'0000 + off && (t.pte & PTE_W));
	}
	// A partial protect splits the second: only the page asked loses W, and is recorded.
	sv::Gather g2;
	CHECK(sv::protect(s, ph, tabs, 0x40'0000, 0x1000, sv::ProtR, g2).st == sv::Status::ok);
	CHECK(g2.n == 1 && g2.va[0] == 0x40'0000);
	CHECK(!(sv::translate(s, ph, 0x40'0000).pte & PTE_W) &&
	      !(sv::translate(s, ph, 0x40'0000).pte & PTE_D));
	CHECK(sv::translate(s, ph, 0x40'1000).pte & PTE_W);
	// Adding a permission records nothing (§4.4).
	sv::Gather g3;
	CHECK(sv::protect(s, ph, tabs, 0x40'0000, 0x1000, sv::ProtR | sv::ProtW, g3).st ==
	      sv::Status::ok);
	CHECK(g3.n == 0);
	// clear_ad (LLD-02.4's SCAN): W and D go, the rest stays, and only what changed is recorded.
	sv::Gather g5;
	const sv::StepResult cleaned = sv::clear_ad(s, ph, tabs, 0x40'0000, 0x3000, g5);
	CHECK(cleaned.st == sv::Status::ok && cleaned.next == 0x40'3000);
	CHECK(g5.n == 3 && g5.va[0] == 0x40'0000 && g5.va[2] == 0x40'2000 && g5.n_leaf_frames == 0);
	for (u64 off : {0x0ull, 0x2000ull}) {
		const sv::Translation t = sv::translate(s, ph, 0x40'0000 + off);
		CHECK(t.ok && t.pa == kRam + 0x40'0000 + off &&
		      (t.pte & (PTE_R | PTE_A | PTE_W | PTE_D)) == (PTE_R | PTE_A));
	}
	CHECK(sv::translate(s, ph, 0x40'3000).pte & PTE_W);
	sv::Gather g6;
	CHECK(sv::clear_ad(s, ph, tabs, 0x40'0000, 0x3000, g6).st == sv::Status::ok && g6.n == 0);
	CHECK(sv::clear_ad(s, ph, tabs, 0x80'0000, 0x2000, g6).st == sv::Status::ok && g6.n == 0);
	// A split the budget refuses changes nothing.
	REQUIRE(sv::map(s, ph, tabs, 0x100'0000, kRam + 0x100'0000, 0x20'0000, sv::ProtR,
	                sv::Attr::Cached, 0, false) == sv::Status::ok);
	tabs.refuse_after = 0;
	sv::Gather g4;
	CHECK(sv::unmap(s, ph, tabs, 0x100'1000, 0x1000, g4).st == sv::Status::no_memory);
	CHECK(g4.n == 0 && sv::translate(s, ph, 0x100'1000).ok &&
	      sv::translate(s, ph, 0x100'1000).level == 1);
	CHECK(sv::map(s, ph, tabs, 0x200'0000, kRam, 0, sv::ProtR, sv::Attr::Cached, 0, false) ==
	      sv::Status::invalid);
}

// ---- §4.8
// ------------------------------------------------------------------------------------------

KAOS_HOST_TEST(sv, upper_half, MachineBuilder::qemu_virt().cores(1))
{
	for (u8 levels : {u8(3), u8(4)}) {
		HostTables tabs{m};
		HostPhys ph{m};
		const sv::KRoot k = make_kernel_root(m, tabs, levels);
		sv::Space s{};
		REQUIRE(sv::space_init(s, ph, tabs, k, 1) == sv::Status::ok);
		CHECK(s.levels == levels && s.tables == 1);
		CHECK(sv::upper_half_mismatch(s, ph, k) == sv::kPtes);
		for (u32 i = 0; i < 256; i++) {
			CHECK(ph.table(s.root_pa)[i] == 0);
		}
		// A kernel access through the user root reaches the kernel's mapping (the image sits under
		// entry 511 in both modes).
		auto rd = [&](PhysAddr pa, std::uint64_t& v) { return m.read_phys64(pa, v); };
		const Walk w = walk(rd, paging_of(levels), s.root_pa, layout::KERNEL_LINK_BASE);
		CHECK_MSG(w.ok && w.pa == kRam + (2 << 20) && (w.pte & PTE_G),
		          "a kernel access through the user root faults");
	}
}

// ---- §4.3, §4.5: unmap in steps, T2 and T3
// ---------------------------------------------------------

KAOS_HOST_TEST(sv, unmap_gather, MachineBuilder::qemu_virt().cores(2).tlb_prefetch(true))
{
	HostTables tabs{m};
	HostPhys ph{m};
	HostTlbPlatform plat{m};
	start_cores(m, plat, 2);
	HostTlb tlb{plat};
	tlb.init(16, 2);
	const sv::KRoot k = make_kernel_root(m, tabs, 3);
	sv::Space s{};
	REQUIRE(sv::space_init(s, ph, tabs, k, 1) == sv::Status::ok);
	// 600 pages over two level-0 tables' worth: 0x20'0000 .. 0x45'8000.
	REQUIRE(sv::map(s, ph, tabs, 0x20'0000, kRam + 0x100'0000, u64{600} * 0x1000,
	                sv::ProtR | sv::ProtW, sv::Attr::Cached, sv::MAP_NO_LARGE,
	                false) == sv::Status::ok);
	for (u32 c : {0u, 1u}) {
		m.on_core(c, [&] {
			tlb.switch_to(s);
			m.resume_user(c); // every leaf cached on both cores
		});
	}
	const u16 n = mm::asid_number(s.asid);
	m.on_core(0, [&] {
		u64 va = 0x20'0000, end = 0x20'0000 + 600 * 0x1000;
		u32 steps = 0;
		while (va < end) {
			sv::Gather g;
			const sv::StepResult r = sv::unmap(s, ph, tabs, va, end - va, g);
			REQUIRE(r.st == sv::Status::ok);
			CHECK(g.n_leaf_frames <= sv::UNMAP_STEP_LEAVES);
			if (steps == 0) {
				CHECK(r.next == 0x20'0000 + 512 * 0x1000);
				CHECK(g.all); // 64 VAs overflowed, and the first L0 table was emptied whole
				CHECK(g.n_table_frames == 1);
			}
			tlb.flush(g);
			const auto t2 = m.check_unmapped(n, va, r.next - va);
			CHECK_MSG(t2.empty(), t2.empty() ? "" : keep(t2.front()));
			sv::release_tables(g, tabs, s.domain);
			va = r.next;
			steps++;
		}
		CHECK(steps == 2);
	});
	CHECK(s.leaves == 0);
	CHECK(tabs.given ==
	      1); // the emptied level-0 table went back; the part-used one and the L1 stay
	const auto t13 = m.check_tlb();
	CHECK_MSG(t13.empty(), t13.empty() ? "" : keep(t13.front()));
}

// ---- §4.6: ASIDs
// ----------------------------------------------------------------------------------

namespace {

// Random switches of `spaces` spaces on `cores` cores with `bits` of ASID; after each, every
// loaded space's number is distinct, and T4 holds (the machine's checks).
const char* rollover_run(HostMachine& m, u32 cores, u32 bits, u32 nspaces, bool remote_flush,
                         u64& rollovers)
{
	HostTables tabs{m};
	HostPhys ph{m};
	HostTlbPlatform plat{m};
	plat.remote_flush = remote_flush;
	start_cores(m, plat, cores);
	HostTlb tlb{plat};
	tlb.init(bits, cores);
	if (tlb.flush_mode()) {
		return "flush mode";
	}
	const sv::KRoot k = make_kernel_root(m, tabs, 3);
	std::vector<sv::Space> spaces(nspaces);
	for (u32 i = 0; i < nspaces; i++) {
		if (sv::space_init(spaces[i], ph, tabs, k, i) != sv::Status::ok) {
			return "space_init";
		}
		if (sv::map(spaces[i], ph, tabs, 0x1'0000, kRam + 0x10'0000 + u64{i} * 0x1000, 0x1000,
		            sv::ProtR, sv::Attr::Cached, 0, false) != sv::Status::ok) {
			return "map";
		}
	}
	std::mt19937_64 rng(m.config().seed + bits);
	for (u32 step = 0; step < 2000; step++) {
		const u32 c = u32(rng() % cores);
		sv::Space& s = spaces[rng() % nspaces];
		m.on_core(c, [&] {
			tlb.switch_to(s);
			(void)m.translate(c, 0x1'0000, false, false, true); // the TLB holds the space's page
		});
		std::map<u16, const sv::Space*> loaded;
		for (u32 i = 0; i < cores; i++) {
			const auto* ls = reinterpret_cast<const sv::Space*>(plat.tlbs[i].loaded_space);
			if (!ls) {
				continue;
			}
			const u16 num = mm::asid_number(ls->asid);
			if (m.core(i).asid != num) {
				return "a core runs a number its space no longer has";
			}
			auto [it, fresh] = loaded.emplace(num, ls);
			if (!fresh && it->second != ls) {
				return "duplicate number: two loaded spaces share an ASID";
			}
		}
		m.run_checks();
		if (!m.failures().empty()) {
			return "the machine's checks failed (T4)";
		}
	}
	rollovers = tlb.rollovers();
	return nullptr;
}

} // namespace

KTEST_CASE(tlb, asid_rollover)
{
	struct Shape {
		u32 cores, bits, spaces;
	};
	for (const Shape sh : {Shape{2, 2, 6}, Shape{4, 4, 40}}) {
		auto m = MachineBuilder::qemu_virt().cores(sh.cores).seed(11).build();
		u64 rollovers = 0;
#ifndef KAOS_HOST_TLB_FLAW_NO_REMOTE_FLUSH
		const char* why = rollover_run(*m, sh.cores, sh.bits, sh.spaces, true, rollovers);
#else
		const char* why =
		    rollover_run(*m, sh.cores, sh.bits, sh.spaces, false, rollovers); // the control
#endif
		CHECK_MSG(why == nullptr,
		          why ? keep(std::string(why) +
		                     (m->failures().empty() ? "" : ": " + m->failures().front()))
		              : "");
		CHECK(rollovers > 10);
		m->detach_hooks();
		if (why) {
			break;
		}
	}
}

// A space kept on a core across two rollovers, while another core that ran it at the first one
// took it up again and left: it still has its number.
KAOS_HOST_TEST(tlb, kept_twice, MachineBuilder::qemu_virt().cores(2))
{
	HostTables tabs{m};
	HostPhys ph{m};
	HostTlbPlatform plat{m};
	start_cores(m, plat, 2);
	HostTlb tlb{plat};
	tlb.init(2, 2);
	const sv::KRoot k = make_kernel_root(m, tabs, 3);
	sv::Space s[4]{};
	for (u32 i = 0; i < 4; i++) {
		REQUIRE(sv::space_init(s[i], ph, tabs, k, i) == sv::Status::ok);
	}
	m.on_core(1, [&] { tlb.switch_to(s[0]); });
	m.on_core(0, [&] {
		for (u32 i : {1u, 2u, 0u, 3u}) {
			tlb.switch_to(s[i]);
		}
		CHECK(tlb.rollovers() == 1);
		for (u32 i : {0u, 1u, 2u}) {
			tlb.switch_to(s[i]);
		}
		CHECK(tlb.rollovers() == 2);
		tlb.switch_to(s[0]);
	});
	CHECK_MSG(m.core(1).asid == mm::asid_number(s[0].asid),
	          "a core runs a number its space no longer has");
}

KAOS_HOST_TEST(tlb, flush_mode, MachineBuilder::qemu_virt().cores(4).tlb_prefetch(true))
{
	HostTables tabs{m};
	HostPhys ph{m};
	HostTlbPlatform plat{m};
	start_cores(m, plat, 4);
	HostTlb tlb{plat};
	tlb.init(2, 4); // 3 numbers for 4 cores: every space runs as number 0, every switch flushes
	CHECK(tlb.flush_mode());
	const sv::KRoot k = make_kernel_root(m, tabs, 3);
	sv::Space a{}, b{};
	REQUIRE(sv::space_init(a, ph, tabs, k, 1) == sv::Status::ok);
	REQUIRE(sv::space_init(b, ph, tabs, k, 2) == sv::Status::ok);
	REQUIRE(sv::map(a, ph, tabs, 0x1'0000, kRam + 0x10'0000, 0x1000, sv::ProtR, sv::Attr::Cached, 0,
	                false) == sv::Status::ok);
	REQUIRE(sv::map(b, ph, tabs, 0x1'0000, kRam + 0x20'0000, 0x1000, sv::ProtR, sv::Attr::Cached, 0,
	                false) == sv::Status::ok);
	for (int i = 0; i < 6; i++) {
		m.on_core(0, [&] {
			tlb.switch_to(i % 2 ? b : a);
			m.resume_user(0);
			CHECK(m.core(0).asid == 0);
			CHECK(*m.translate(0, 0x1'0000, false, false, true) ==
			      kRam + (i % 2 ? 0x20'0000 : 0x10'0000));
		});
	}
	CHECK(a.asid == 0 && b.asid == 0);
	CHECK((a.cores & 1) == 0); // left when b was loaded last
}

// T5 holds for a global flush, and the check reports a per-ASID one.
KTEST_CASE(tlb, t5_kernel)
{
	for (bool global : {true, false}) {
		auto m = MachineBuilder::qemu_virt().cores(2).build();
		HostTables tabs{*m};
		HostPhys ph{*m};
		HostTlbPlatform plat{*m};
		start_cores(*m, plat, 2);
		HostTlb tlb{plat};
		tlb.init(16, 2);
		const sv::KRoot k = make_kernel_root(*m, tabs, 3);
		sv::Space s{};
		REQUIRE(sv::space_init(s, ph, tabs, k, 1) == sv::Status::ok);
		for (u32 c : {0u, 1u}) {
			m->on_core(c, [&] {
				tlb.switch_to(s);
				CHECK(m->translate(c, layout::KERNEL_LINK_BASE, false, true, false).has_value());
			});
		}
		// The kernel's image page moves (a kernel mapping change below the fixed root entries).
		const sv::Translation t = sv::translate(s, ph, layout::KERNEL_LINK_BASE);
		REQUIRE(t.ok && (t.pte & PTE_G));
		sv::Space kspace = s; // walk the kernel's tables through the user root: they are shared
		u64* pte = nullptr;
		{
			u64 table = kspace.root_pa;
			for (u8 l = 2;; l--) {
				u64* p = ph.table(table) + sv::level_index(layout::KERNEL_LINK_BASE, l);
				if (sv::is_leaf(*p)) {
					pte = p;
					break;
				}
				table = pte_pa(*p);
			}
		}
		*pte = pte_leaf(kRam + (8 << 20), PTE_KERN_RX);
		m->on_core(0, [&] {
			sv::Gather g; // space null: kernel mappings
			g.record(layout::KERNEL_LINK_BASE);
			if (global) {
				tlb.flush(g);
			} else {
				for (u32 c : {0u, 1u}) {
					m->on_core(
					    c, [&] { m->sfence(mm::asid_number(s.asid), layout::KERNEL_LINK_BASE); });
				}
			}
		});
		const auto found = m->check_tlb();
		bool t5 = false;
		for (const auto& f : found) {
			t5 = t5 || f.find("kernel mapping changed without a global flush") != std::string::npos;
		}
		CHECK_MSG(t5 == !global, global ? "a global flush left a stale kernel entry"
		                                : "T5 missed a per-ASID flush of a kernel mapping");
		m->detach_hooks();
	}
}

KAOS_HOST_TEST(tlb, spurious, MachineBuilder::qemu_virt().cores(1))
{
	HostTables tabs{m};
	HostPhys ph{m};
	HostTlbPlatform plat{m};
	start_cores(m, plat, 1);
	HostTlb tlb{plat};
	tlb.init(16, 1);
	const sv::KRoot k = make_kernel_root(m, tabs, 3);
	sv::Space s{};
	REQUIRE(sv::space_init(s, ph, tabs, k, 1) == sv::Status::ok);
	REQUIRE(sv::map(s, ph, tabs, 0x1'0000, kRam + 0x10'0000, 0x1000, sv::ProtR, sv::Attr::Cached, 0,
	                false) == sv::Status::ok);
	m.on_core(0, [&] {
		tlb.switch_to(s);
		CHECK(tlb.fix_spurious(s, ph, 0x1'0123, false, false));  // the PTE allows a read
		CHECK(!tlb.fix_spurious(s, ph, 0x1'0123, true, false));  // not a write
		CHECK(!tlb.fix_spurious(s, ph, 0x2'0000, false, false)); // not mapped
		CHECK(plat.tlbs[0].spurious == 1);
	});
}

// ---- tlb_checks: T1-T5 under random work
// ---------------------------------------------------------

namespace {

enum class Break : u8 { none, t1, t2, t3, t4, t5 };

// Four cores, twelve spaces and seven ASIDs: maps, unmaps, protects, switches, whole tables
// emptied, spaces ended and made again, and kernel pages moved. T2 is checked at the first free of
// each step, the machine's checks after every operation. Returns the first failure.
std::string random_work(HostMachine& m, u32 ops, Break broken)
{
	constexpr u32 kCores = 4, kSpaces = 12, kRegions = 3, kPages = 24;
	constexpr u64 kBig = 2ull << 20, kBase = 4 * kBig;
	HostTables tabs{m};
	HostPhys ph{m};
	HostTlbPlatform plat{m};
	start_cores(m, plat, kCores);
	HostTlb tlb{plat};
	tlb.init(3, kCores);
	const sv::KRoot k = make_kernel_root(m, tabs, 3);
	m.set_kernel_root(k.root_pa);
	plat.kernel_root = k.root_pa;
	plat.remote_flush = broken != Break::t4;
	plat.kernel_by_asid = broken == Break::t5;

	std::vector<u32> frames;
	frames.reserve(4096);
	for (u32 i = 0; i < 4096; i++) {
		frames.push_back(u32((kRam + 0x100'0000) >> 12) + i);
	}
	std::vector<sv::Space> spaces(kSpaces);
	std::mt19937_64 rng(m.config().seed);
	const auto pick = [&](u32 n) { return u32(rng() % n); };
	u64 hits = 0;
	std::string bad;
	const auto note = [&](const std::vector<std::string>& found) {
		if (bad.empty() && !found.empty()) {
			bad = found.front();
		}
	};
	const auto give_leaf = [&](u64 entry) {
		m.note_frame_free(entry >> 12);
		frames.push_back(u32(entry >> 12));
	};

	// Ends a step on [va, va + len): the first free comes after every core's fence (T2).
	const auto finish = [&](sv::Space& s, sv::Gather& g, u64 va, u64 len) {
		bool checked = false;
		const auto before_free = [&] {
			if (!checked) {
				checked = true;
				note(m.check_unmapped(mm::asid_number(s.asid), va, len));
			}
		};
		struct Tables {
			HostTables& t;
			const std::function<void()>& before;
			u64 take(u32 d) { return t.take(d); }
			void give(u32 d, u64 pa)
			{
				before();
				t.give(d, pa);
			}
		};
		const std::function<void()> before = before_free;
		Tables al{tabs, before};
		std::vector<u64> vas(g.va, g.va + g.n);
		if (broken == Break::t1) { // the leaves go back before the flush
			for (u32 i = 0; i < g.n_leaf_frames; i++) {
				give_leaf(g.leaf_frames[i]);
			}
			if (g.n_leaf_frames != 0) {
				m.run_checks();
			}
			g.n_leaf_frames = 0;
		}
		if (broken == Break::t2) { // the initiator believes it is alone
			plat.started_mask = u64{1} << m.current_core();
		}
		plat.leaf_only = broken == Break::t3 ? &vas : nullptr;
		tlb.finish(g, al, s.domain, [&](u64 e) {
			before_free();
			give_leaf(e);
		});
		before_free();
		plat.leaf_only = nullptr;
		plat.started_mask = (u64{1} << kCores) - 1;
	};
	const auto unmap = [&](sv::Space& s, u64 va, u64 len) {
		sv::Gather g;
		for (u64 at = va; at < va + len;) {
			const sv::StepResult r = sv::unmap(s, ph, tabs, at, va + len - at, g);
			finish(s, g, at, r.next - at);
			at = r.next;
		}
	};
	const auto make = [&](u32 i) {
		if (sv::space_init(spaces[i], ph, tabs, k, i) != sv::Status::ok) {
			bad = "space_init";
		}
	};
	for (u32 i = 0; i < kSpaces; i++) {
		make(i);
	}
	u64* kpte = nullptr;
	for (u64 table = k.root_pa, l = 2;; l--) {
		u64* p = ph.table(table) + sv::level_index(layout::KERNEL_LINK_BASE, u8(l));
		if (sv::is_leaf(*p)) {
			kpte = p;
			break;
		}
		table = pte_pa(*p);
	}

	for (u32 op = 0; op < ops && bad.empty(); op++) {
		const u32 c = pick(kCores), i = pick(kSpaces);
		sv::Space& s = spaces[i];
		const u64 region = kBase + pick(kRegions) * kBig;
		const u32 first = pick(kPages), n = 1 + pick(kPages - first);
		const u64 va = region + u64{first} * PAGE_SIZE, len = u64{n} * PAGE_SIZE;
		m.on_core(c, [&] {
			switch (pick(16)) {
			case 0:
			case 1:
			case 2:
			case 3: // map the pages of the range that are free
				for (u32 at = 0; at < n && !frames.empty(); at++) {
					const u32 x = pick(u32(frames.size())), f = frames[x];
					if (sv::map(s, ph, tabs, va + u64{at} * PAGE_SIZE, u64{f} << 12, PAGE_SIZE,
					            sv::ProtR | sv::ProtW, sv::Attr::Cached, 0,
					            false) == sv::Status::ok) {
						frames[x] = frames.back();
						frames.pop_back();
						m.note_frame_alloc(f);
					}
				}
				break;
			case 4:
			case 5:
				unmap(s, va, len);
				break;
			case 6: { // read-only, then the write permission is gone everywhere
				sv::Gather g;
				(void)sv::protect(s, ph, tabs, va, len, sv::ProtR, g);
				finish(s, g, va, len);
				break;
			}
			case 7: // the region with its table
				unmap(s, region, kBig);
				break;
			case 8:
				if (pick(8) == 0) { // the space ends, and another takes its place
					unmap(s, kBase, kRegions * kBig);
					tlb.teardown(s);
					sv::release_space(s, ph, tabs);
					make(i);
				}
				break;
			case 9:
				if (pick(8) == 0) {
					const u64 to = kRam + ((8ull + pick(4)) << 20);
					if (pte_pa(*kpte) != to) {
						*kpte = pte_leaf(to, PTE_KERN_RX);
						sv::Gather g;
						g.record(layout::KERNEL_LINK_BASE);
						tlb.flush(g);
					}
				}
				break;
			default: { // run in the space: its pages, and the kernel's, reach this core's TLB
				tlb.switch_to(s);
				for (u32 t = 0; t < 6; t++) {
					const u64 at = kBase + pick(kRegions) * kBig + u64{pick(kPages)} * PAGE_SIZE;
					hits += m.translate(c, at, pick(2) != 0, false, true).has_value() ? 1 : 0;
				}
				(void)m.translate(c, layout::KERNEL_LINK_BASE, false, true, false);
				break;
			}
			}
		});
		m.run_checks();
		note(m.failures());
	}
	if (bad.empty() && (tlb.rollovers() < 100 || hits < ops / 2)) {
		bad = "too little happened: " + std::to_string(tlb.rollovers()) + " rollovers, " +
		      std::to_string(hits) + " hits";
	}
	m.detach_hooks();
	return bad;
}

} // namespace

KTEST_CASE(tlb, tlb_checks)
{
	auto m = MachineBuilder::qemu_virt().cores(4).seed(5).build();
	const std::string why = random_work(*m, 100'000, Break::none);
	CHECK_MSG(why.empty(), keep(why));
}

KTEST_CASE(tlb, tlb_controls)
{
	struct Control {
		Break broken;
		const char* because;
	};
	for (const Control& c : {Control{Break::t1, "stale translation"},
	                         Control{Break::t2, "stale entry after unmap/protect"},
	                         Control{Break::t3, "freed table frame"},
	                         Control{Break::t4, "reused with old-generation entries"},
	                         Control{Break::t5, "kernel mapping changed without a global flush"}}) {
		auto m = MachineBuilder::qemu_virt().cores(4).seed(5).build();
		const std::string why = random_work(*m, 20'000, c.broken);
		CHECK_MSG(why.find(c.because) != std::string::npos,
		          keep(std::string("wanted '") + c.because + "', got '" + why + "'"));
	}
}
