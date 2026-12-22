// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The machine under the models of the kernel's Vm: frames, each used once, so that any use after
// its free is an error; page tables in them; and cores with a TLB, which run the kernel's Tlb.
#pragma once

#include "kaos/check/checked_world.hpp"

#include <array>
#include <crucible/space.hpp>
#include <cstdint>
#include <kaos/memory/units.hpp>
#include <mm/tlb.hpp>

namespace kaos::model::machine {

namespace ck = kaos::check;
namespace mem = kaos::mem;
namespace mm = kaos::core::mm;
namespace sv = kaos::crucible::sv;
using kaos::sync::Order;
using mem::Pfn;
using std::uint32_t;
using std::uint64_t;

constexpr uint32_t kFrames = 40, kCores = 2;
constexpr uint64_t kPage = mem::kPageSize;
constexpr int kCoreEvent = 3; // the first core's counter, after the object kernel's three...
inline int g_core_event = kCoreEvent; // ...unless the model has more

struct alignas(4096) Ram {
	std::array<std::array<uint64_t, 512>, kFrames> page;
};
inline Ram g_ram;
inline std::array<mem::Frame, kFrames> g_records;
inline std::array<bool, kFrames> g_freed;
inline uint32_t g_next; // the next frame never used

struct Hw { // a core's satp and TLB
	uint64_t root;
	bool leaf;
	Pfn frame;
};
inline std::array<Hw, kCores> g_hw;
inline std::array<mm::CoreTlb, kCores> g_tlbs;
inline std::array<mm::ShootReq, kCores> g_reqs;
inline std::array<std::int64_t, kCores> g_seen;
inline uint64_t g_asid_lock;
inline uint32_t g_setup_core; // what `reset` does, it does on this core

inline uint64_t* frame_at(uint64_t pfn)
{
	ck::expect(pfn != 0 && pfn < g_next && !g_freed[pfn % kFrames], "a frame used after its free");
	return g_ram.page[pfn % kFrames].data();
}
inline Pfn frame_take()
{
	const Pfn p = g_next++;
	ck::expect(p < kFrames, "out of the model's frames");
	ck::observe(p);
	return p % kFrames;
}
inline void frame_give(uint64_t pfn)
{
	(void)frame_at(pfn);
	g_freed[pfn % kFrames] = true;
}

struct Phys {
	uint64_t* table(uint64_t pa) { return frame_at(pa / kPage); }
};
struct Tables {
	uint64_t take(uint32_t) { return uint64_t{frame_take()} * kPage; }
	void give(uint32_t, uint64_t pa) { frame_give(pa / kPage); }
};
inline Phys g_phys;
inline Tables g_tables;

// For m8 and m10, whose cores run no program: nothing to flush.
struct NoTlb {
	bool fix_spurious(sv::Space& s, Phys& ph, uint64_t va, bool write, bool) const
	{
		const sv::Translation t = sv::translate(s, ph, va);
		return t.ok && (!write || (t.pte & kaos::crucible::PTE_W) != 0);
	}
	template <class Free>
	void finish(sv::Gather& g, Tables& al, uint32_t domain, Free free_leaf) const
	{
		sv::release_tables(g, al, domain);
		for (uint32_t i = 0; i < g.n_leaf_frames; i++) {
			free_leaf(g.leaf_frames[i]);
		}
		g.n_leaf_frames = 0;
	}
	void flush(sv::Gather&) const {}
};
inline NoTlb g_no_tlb;

inline uint32_t self()
{
	const int t = ck::current_thread();
	return t >= 0 ? uint32_t(t) : g_setup_core;
}
inline void wait_event()
{
	const uint32_t me = self();
	ck::kernel_wait_above(g_core_event + int(me), g_seen[me]);
	g_seen[me] = ck::kernel_load(g_core_event + int(me));
}

// m9's: a model thread is a core, whose TLB keeps kVa's leaf until a fence reaches it.
template <class M> struct Cores {
	using W = M;
	static constexpr uint32_t ASID_BITS_MAX = 3;
	mm::Tlb<Cores>* tlb = nullptr;

	uint32_t self() { return machine::self(); }
	mm::CoreTlb& core_tlb(uint32_t i) { return g_tlbs[i]; }
	mm::ShootReq& req(uint32_t i) { return g_reqs[i]; }
	uint64_t started() { return (uint64_t{1} << kCores) - 1; }
	void switch_space(uint64_t root, uint16_t, bool)
	{
		g_hw[machine::self()] = {.root = root, .leaf = false, .frame = 0};
	}
	uint64_t leave_root()
	{
		switch_space(0, 0, false);
		return 0;
	}
	void tlb_flush(uint16_t, const uint64_t*, uint32_t n, bool all)
	{
		ck::observe(uint64_t{n} << 1 | uint64_t{all}); // the request's fields are plain
		if (n != 0 || all) {
			g_hw[machine::self()].leaf = false;
		}
	}
	void tlb_flush_global(const uint64_t*, uint32_t, bool) {}
	void tlb_flush_all() { g_hw[machine::self()].leaf = false; }
	void icache_sync_local() {}
	void lock()
	{
		while (W::exchange(&g_asid_lock, 1, Order::acquire) != 0) {
			tlb->answer_remote();
			wait_event();
		}
	}
	void unlock() { W::store(&g_asid_lock, 0, Order::release); }
	void send_ipi(uint64_t targets, bool)
	{
		for (uint64_t m = targets; m != 0; m &= m - 1) {
			ck::kernel_add(g_core_event + __builtin_ctzll(m));
		}
	}
	uint64_t wait_begin() { return 0; }
	void wait_step(uint64_t, uint64_t) { wait_event(); }
	void answered(uint32_t i) { ck::kernel_add(g_core_event + int(i)); }
};

// The world of the frames' records.
template <class W> struct FrameWorld : W {
	static mem::Frame* frame(Pfn p)
	{
		(void)frame_at(p);
		return &g_records[p];
	}
	static uint64_t node_load(Pfn p, unsigned word) { return frame_at(p)[word]; }
	static void node_store(Pfn p, unsigned word, uint64_t v) { frame_at(p)[word] = v; }
	static void zero_frame(Pfn) {} // new, so zero
	static Pfn alloc(bool)
	{
		const Pfn p = frame_take();
		mem::set_counts<FrameWorld>(p, 0, 1);
		return p;
	}
	static void free(Pfn p) { frame_give(p); }
};

} // namespace kaos::model::machine
