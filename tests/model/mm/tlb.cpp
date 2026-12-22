// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// tlb.order and asid.fastpath (LLD-01.5 §8, LLD-02.8 §8.2) on the kernel's core::mm::Tlb.
//
// tlb.order: core 0 empties a table of space A and frees it with its page, or links a new one;
// core 1 runs in A and switches to B; core 2 switches from B to A. Each core's walker and TLB are
// modelled here: a leaf and a table pointer may stay cached until a fence reaches them, and the
// walker may run at any point before satp changes. Freed frames are poisoned, so a translation
// that outlives its entry's free reads the poison. The rules and the flaws are those of
// VectraOS's lib/tlblife (BSD-3-Clause), restated for this code.
//
// asid.fastpath: core 0 takes the fast path to a space whose number is of this generation while
// core 1 rolls over: never two spaces with one number.
//
// A model thread is a core. What only its own core touches (its TLB, loaded_space) is plain: it
// follows from the thread's history. Waiting is on a kernel counter per core.
#include "../harness.hpp"
#include "kaos/check/checked_world.hpp"

#include <cstdint>
#include <cstdio>
#include <memory>
#include <mm/tlb.hpp>

namespace {

namespace mm = kaos::core::mm;
namespace sv = kaos::crucible::sv;
namespace ck = kaos::check;
using ck::CheckedWorld;
using ck::Model;
using ck::Region;
using ck::Result;
using kaos::model::Case;
using kaos::sync::Order;
using mm::u16;
using mm::u32;
using mm::u64;

constexpr u32 kCores = 3;
constexpr u64 kPoison = 99;  // a freed frame's content
constexpr u64 kGarbage = 98; // a new table's, before it is written
constexpr u64 kVa = 0x40'0000;
constexpr std::int64_t kQuit = 100;
constexpr std::uint8_t kFlawBound = 2; // every flaw shows within two preemptions

struct Hw { // a core's satp and TLB
	u64 root;
	u16 asid;
	bool leaf, table;
	u16 leaf_asid, table_asid;
	u64 leaf_frame, table_index;
};

struct Memory {
	u64 root_a;   // space A's only root entry: table index + 1, 0 for none
	u64 table[2]; // each table's only PTE: frame index + 1, 0 for none
	u64 frame[2];
	u64 asid_lock;
};

// One model's state. `reset` runs before each execution.
Memory g_mem;
Hw g_hw[kCores];
mm::CoreTlb g_tlbs[kCores];
mm::ShootReq g_reqs[kCores];
sv::Space g_spaces[4];
std::int64_t g_seen[kCores];
u32 g_setup_core;
u32 g_ncores;

u32 self()
{
	const int t = ck::current_thread();
	return t >= 0 ? u32(t) : g_setup_core;
}

// The core waits until something happened to it since it last looked.
void wait_event()
{
	const u32 me = self();
	ck::kernel_wait_above(int(me), g_seen[me]);
	g_seen[me] = ck::kernel_load(int(me));
}

// An access to kVa in space A through this core's TLB, or its walker's speculation.
template <class W> void access()
{
	if (ck::current_thread() < 0) {
		return;
	}
	Hw& h = g_hw[self()];
	if (h.root != g_spaces[0].root_pa) {
		return;
	}
	if (!h.leaf || h.leaf_asid != h.asid) {
		if (!h.table || h.table_asid != h.asid) {
			const u64 r = W::load(&g_mem.root_a, Order::acquire); // the walker's reads are ordered
			if (r == 0) {
				return; // a fault
			}
			h.table = true;
			h.table_asid = h.asid;
			h.table_index = r - 1;
		}
		const u64 pte = W::load(&g_mem.table[h.table_index], Order::acquire);
		ck::expect(pte != kGarbage, "the walker read a table before its contents");
		ck::expect(pte != kPoison, "the walker read a table after its free");
		if (pte == 0 || pte == kGarbage || pte == kPoison) {
			return;
		}
		h.leaf = true;
		h.leaf_asid = h.asid;
		h.leaf_frame = pte - 1;
	}
	ck::expect(W::load(&g_mem.frame[h.leaf_frame], Order::relaxed) != kPoison,
	           "a translation outlived its entry's free");
}

template <class World, u32 Bits> struct ModelPlatform {
	using W = World;
	static constexpr u32 ASID_BITS_MAX = Bits;
	mm::Tlb<ModelPlatform>* tlb = nullptr;

	u32 self() { return ::self(); }
	mm::CoreTlb& core_tlb(u32 i) { return g_tlbs[i]; }
	mm::ShootReq& req(u32 i) { return g_reqs[i]; }
	u64 started() { return (u64{1} << g_ncores) - 1; }
	Hw& hw() { return g_hw[self()]; }
	void drop(u16 asid, bool all)
	{
		Hw& h = hw();
		h.leaf = h.leaf && h.leaf_asid != asid;
		h.table = h.table && !(all && h.table_asid == asid);
	}
	void switch_space(u64 root, u16 asid, bool join)
	{
		access<W>();
		hw().root = root;
		hw().asid = asid;
		if (join) {
			drop(asid, true);
		}
	}
	u64 leave_root()
	{
		switch_space(0, 0, false);
		return 0;
	}
	void tlb_flush(u16 asid, const u64*, u32, bool all)
	{
		ck::observe(u64{asid} << 1 | u64{all}); // the request's fields are plain
		drop(asid, all);
	}
	void tlb_flush_global(const u64*, u32, bool) {}
	void tlb_flush_all()
	{
		hw().leaf = false;
		hw().table = false;
	}
	void icache_sync_local() {}
	void lock()
	{
		while (W::exchange(&g_mem.asid_lock, 1, Order::acquire) != 0) {
			tlb->answer_remote();
			wait_event();
		}
	}
	void unlock()
	{
		W::store(&g_mem.asid_lock, 0, Order::release);
		if (ck::current_thread() >= 0) {
			for (u32 i = 0; i < g_ncores; i++) {
				ck::kernel_add(int(i));
			}
		}
	}
	void send_ipi(u64 targets, bool)
	{
		for (u64 m = targets; m != 0; m &= m - 1) {
			ck::kernel_add(__builtin_ctzll(m));
		}
	}
	u64 wait_begin() { return 0; }
	void wait_step(u64, u64) { wait_event(); }
	void answered(u32 i) { ck::kernel_add(int(i)); }
};

template <class P> void serve(mm::Tlb<P>& tlb, std::int64_t quit)
{
	for (;;) {
		const bool last = g_seen[self()] >= quit;
		access<typename P::W>();
		tlb.answer_remote();
		access<typename P::W>();
		if (last) {
			return;
		}
		wait_event();
	}
}

template <class T> Region words(T& at, std::size_t bytes, const char* name)
{
	return Region{std::as_writable_bytes(std::span(&at, 1)).subspan(0, bytes), -1, false, name};
}

template <class Tlb> void common(Model& m, Tlb& tlb, bool flaw)
{
	m.regions = {words(g_mem, sizeof(g_mem), "memory"), words(tlb, sizeof(tlb), "tlb")};
	for (u32 i = 0; i < g_ncores; i++) {
		m.regions.push_back(words(g_tlbs[i], 24, "core"));
		m.regions.push_back(words(g_reqs[i], 8, "request"));
	}
	for (sv::Space& s : g_spaces) {
		m.regions.push_back(words(s, 24, "space"));
	}
	m.counters = int(g_ncores);
	if (flaw) {
		m.preemption_bound = kFlawBound;
	}
}

void reset_state()
{
	g_mem = {};
	for (u32 i = 0; i < kCores; i++) {
		g_hw[i] = {};
		g_tlbs[i] = {};
		g_reqs[i] = {};
		g_seen[i] = 0;
	}
	for (u32 i = 0; i < 4; i++) {
		g_spaces[i] = {};
		g_spaces[i].root_pa = u64{i + 1} << 12;
	}
}

enum class Change : std::uint8_t { unmap, link };

template <class W> Result order(const char* name, u32 bits, Change change)
{
	using P = ModelPlatform<W, 3>;
	static P p;
	static mm::Tlb<P> tlb{p};
	p.tlb = &tlb;
	g_ncores = 3;
	Model m;
	m.name = name;
	common(m, tlb, !std::is_same_v<W, CheckedWorld>);
	m.reset = [bits, change] {
		reset_state();
		g_mem.root_a = change == Change::unmap ? 1 : 0;
		g_mem.table[0] = 1;
		g_mem.table[1] = kGarbage;
		std::construct_at(&tlb, p); // the checker clears the regions first
		tlb.init(bits, 3);
		for (u32 c : {1u, 2u}) {
			g_setup_core = c;
			tlb.switch_to(g_spaces[c - 1]);
		}
	};
	m.threads = {[change] {
		             if (change == Change::link) {
			             W::store(&g_mem.table[1], 2, Order::relaxed);
			             sv::detail::link<W>(&g_mem.root_a, 2);
		             } else {
			             sv::Gather g;
			             g.space = &g_spaces[0];
			             (void)W::exchange(&g_mem.table[0], 0, Order::relaxed);
			             g.record(kVa);
			             g.leaf_frames[g.n_leaf_frames++] = 0;
			             (void)W::exchange(&g_mem.root_a, 0, Order::relaxed);
			             g.table_frames[g.n_table_frames++] = 0;
			             struct {
				             u64 take(u32) { return 0; }
				             void give(u32, u64 t)
				             {
					             W::store(&g_mem.table[t], kPoison, Order::relaxed);
				             }
			             } al;
			             tlb.finish(g, al, 0, [](u64 f) {
				             W::store(&g_mem.frame[f], kPoison, Order::relaxed);
			             });
		             }
		             ck::kernel_add(1, kQuit);
		             ck::kernel_add(2, kQuit);
	             },
	             [] {
		             access<W>();
		             tlb.switch_to(g_spaces[1]);
		             serve(tlb, kQuit);
	             },
	             [] {
		             tlb.switch_to(g_spaces[0]);
		             serve(tlb, kQuit);
	             }};
	return ck::check(m);
}

template <class W> Result fastpath()
{
	using P = ModelPlatform<W, 2>;
	static P p;
	static mm::Tlb<P> tlb{p};
	p.tlb = &tlb;
	g_ncores = 2;
	Model m;
	m.name = "asid.fastpath";
	common(m, tlb, !std::is_same_v<W, CheckedWorld>);
	// Core 0 runs A and core 1 runs B; C has the third and last number. D needs a rollover.
	m.reset = [] {
		reset_state();
		std::construct_at(&tlb, p);
		tlb.init(2, 2);
		g_setup_core = 0;
		tlb.switch_to(g_spaces[0]);
		g_setup_core = 1;
		tlb.switch_to(g_spaces[2]);
		tlb.switch_to(g_spaces[1]);
	};
	const auto go = [](u32 to) {
		return [to] {
			tlb.switch_to(g_spaces[to]);
			ck::kernel_add(0, kQuit);
			ck::kernel_add(1, kQuit);
			serve(tlb, 2 * kQuit);
		};
	};
	m.threads = {go(2), go(3)};
	m.final = [](std::span<const bool> done,
	             std::span<const std::int64_t>) -> std::optional<std::string> {
		for (bool d : done) {
			if (!d) {
				return "a thread never finished";
			}
		}
		if (g_hw[0].asid == g_hw[1].asid) {
			return "one number for two spaces";
		}
		return std::nullopt;
	};
	return ck::check(m);
}

template <mm::TlbFlaws F> struct Flawed : CheckedWorld {
	static constexpr mm::TlbFlaws tlb_flaws = F;
};
struct RelaxedLink : CheckedWorld { // a table's pointer without its release
	static void store(void* p, std::uint64_t v, Order o)
	{
		CheckedWorld::store(p, v, p == &g_mem.root_a ? Order::relaxed : o);
	}
};

using E = Case::Expect;
// The case table: if it cannot be built, the run cannot start either.
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const Case kCases[] = {
    {"tlb.order", E::pass, [] { return order<CheckedWorld>("tlb.order", 3, Change::unmap); },
	 nullptr, true},
    {"tlb.order.flush-mode", E::pass,
	 [] { return order<CheckedWorld>("tlb.order.flush-mode", 0, Change::unmap); }, nullptr, true},
    {"tlb.order.link", E::pass,
	 [] { return order<CheckedWorld>("tlb.order.link", 3, Change::link); }, nullptr, true},
    {"tlb.order.flaw.clear-mark-first", E::flaw,
	 [] { return order<Flawed<mm::TlbFlaws{.clear_mark_first = true}>>("cmf", 0, Change::unmap); },
	 "after its free"},
    {"tlb.order.flaw.mask-without-fence", E::flaw,
	 [] { return order<Flawed<mm::TlbFlaws{.read_mask_plainly = true}>>("mwf", 3, Change::unmap); },
	 "its free"},
    {"tlb.order.flaw.free-before-flush", E::flaw,
	 [] { return order<Flawed<mm::TlbFlaws{.free_before_flush = true}>>("fbf", 3, Change::unmap); },
	 "free"},
    {"tlb.order.flaw.table-by-address", E::flaw,
	 [] { return order<Flawed<mm::TlbFlaws{.tables_by_address = true}>>("tba", 3, Change::unmap); },
	 "the walker read a table after its free"},
    {"tlb.order.flaw.link-without-release", E::flaw,
	 [] { return order<RelaxedLink>("lwr", 3, Change::link); },
	 "the walker read a table before its contents"},
    {"asid.fastpath", E::pass, fastpath<CheckedWorld>, nullptr, true},
    {"asid.fastpath.flaw.exchange", E::flaw,
	 fastpath<Flawed<mm::TlbFlaws{.exchange_active = true}>>, "one number for two spaces"},
};

} // namespace

int main(int argc, char** argv)
{
	try {
		return kaos::model::run_cases(argc, argv, kCases);
	} catch (...) {
		std::fputs("tlb: an exception ended the run\n", stderr);
		return 2;
	}
}
