// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The core's TLB side (LLD-01.5 §3.2, §3.3, §4.4-§4.8, §5.3): ASIDs by generation with the fast
// path and the eager rollover, `switch_to` with its join fence, `flush` and `finish`, the shootdown
// protocol, a space's teardown, and the spurious-fault fix. Portable over a platform `P`, which the
// kernel binds to the RV64 Crucible functions, Crucible-Host to its machine and the models to
// the checker, so all of them run this code.
//
// P provides:
//   using W = ...;                 a sync::BitWorld
//   static constexpr u32 ASID_BITS_MAX;   the number map's size, at most 16
//   u32 self();                    CoreTlb& core_tlb(u32 core);   ShootReq& req(u32 core);
//   u64 started();                 (a CoreMask)
//   void switch_space(u64 root_pa, u16 asid, bool join_fence);
//   u64 leave_root();              the kernel's root under ASID_KERNEL in satp; returns its PA
//   void tlb_flush(u16 asid, const u64* va, u32 n, bool all);
//   void tlb_flush_global(const u64* va, u32 n, bool all);        void tlb_flush_all();
//   void icache_sync_local();
//   void lock();  void unlock();   (g_asid_lock, a leaf lock whose spin answers shootdowns)
//   void send_ipi(u64 targets, bool icache_only);
//   u64 wait_begin();  void wait_step(u64 began, u64 targets);    a pause, and the watchdog
//   void answered(u32 initiator);  after its count went down; the kernel has nothing to do
//
// KAOS_ASID_FLAW_NO_RESERVE and KAOS_ASID_FLAW_RESERVE_ONE build the controls of asid_rollover and
// kept_twice.
#pragma once

#include <crucible/space.hpp>
#include <cstddef>
#include <cstdint>
#include <kaos/sync/world.hpp>

namespace kaos::core::mm {

using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using sync::Order;
namespace sv = kaos::crucible::sv;

// §3.2, in the core record (LLD-02.5 places it at CORE_TLB).
struct CoreTlb {
	u64 shoot_in;      // atomic: bit i = core i's request waits for this core
	u64 active_asid;   // atomic: the asid word loaded in satp; 0 after a rollover took it
	u64 reserved_asid; // under the lock: the word kept for this core across a rollover
	u64 loaded_root;   // root PA in satp
	u64 loaded_space;  // Space* loaded, or 0 for the kernel's root
	u32 spurious, sent, answered;
	u32 pad_[3];
};
static_assert(sizeof(CoreTlb) == 64 && offsetof(CoreTlb, loaded_root) == 24);

// §2.5.
enum ShootFlags : u32 {
	ShootAllAsid = 1,   // every entry of `asid` (with Global: every global entry too)
	ShootGlobal = 2,    // kernel mappings: by address with no ASID
	ShootIcache = 4,    // fence.i
	ShootLeaveRoot = 8, // a core with `root_pa` in satp goes to the kernel's root first
	ShootFlushAll = 16, // the rollover's: everything
};

// §3.3, in the core record at CORE_REQ: a core's outgoing request. Only its owner writes it, and
// only while no request of its own is out.
struct ShootReq {
	u32 pending; // atomic: targets yet to answer
	u32 flags;
	u64 asid;
	u64 root_pa;
	u64 space; // Space*, or 0 for kernel requests
	u32 n;     // VAs in `va`
	u32 pad_[7];
	u64 va[sv::SHOOT_RANGE_MAX];
};
static_assert(sizeof(ShootReq) == 576 && offsetof(ShootReq, va) == 64);

// The models' flaws (LLD-01.5 §8: tlb.order, asid.fastpath).
struct TlbFlaws {
	bool clear_mark_first = false;  // the old space's core bit goes before the flush
	bool read_mask_plainly = false; // no fence between the PTE stores and `cores`
	bool free_before_flush = false;
	bool tables_by_address = false; // an unlinked table fenced by address only
	bool exchange_active = false;   // the fast path publishes with an exchange, not a cas
};
template <class W> constexpr TlbFlaws tlb_flaws()
{
	if constexpr (requires { W::tlb_flaws; }) {
		return W::tlb_flaws;
	} else {
		return {};
	}
}

inline constexpr u32 ASID_NUMBER_BITS = 16;
inline constexpr u64 ASID_GEN_ONE = u64(1) << ASID_NUMBER_BITS;
inline constexpr u16 ASID_KERNEL = 0;

constexpr u16 asid_number(u64 a)
{
	return u16(a & (ASID_GEN_ONE - 1));
}
constexpr bool same_gen(u64 a, u64 gen)
{
	return (a & ~(ASID_GEN_ONE - 1)) == gen;
}

template <class P> class Tlb
{
	using W = typename P::W;
	static_assert(sync::BitWorld<W> && P::ASID_BITS_MAX <= ASID_NUMBER_BITS);
	static constexpr TlbFlaws kFlaws = tlb_flaws<W>();
	static constexpr u32 MAP_WORDS = ((u32(1) << P::ASID_BITS_MAX) + 63) / 64;
	static u64 ld(const u64* p) { return W::load(p, Order::relaxed); }
	static void st(u64* p, u64 v) { W::store(p, v, Order::relaxed); }

  public:
	explicit constexpr Tlb(P& p) : p_(p) {}

	// §4.6: `bits` from the probe on core 0. Flush mode when there are no ASIDs to spare.
	void init(u32 bits, u32 cores_online)
	{
		bits_ = bits > P::ASID_BITS_MAX ? P::ASID_BITS_MAX : bits;
		flush_mode_ = bits_ == 0 || ((u64(1) << bits_) - 1) <= cores_online;
		st(&gen_, ASID_GEN_ONE);
		clear_map();
		st(&cursor_, 1);
		rollovers_ = 0;
	}
	bool flush_mode() const { return flush_mode_; }
	u32 asid_bits() const { return bits_; }
	u64 generation() const { return ld(&gen_); }
	u64 rollovers() const { return rollovers_; }

	// From exit_to_user when the thread's space is not the one loaded (LLD-01.2 §4.4 step 2).
	void switch_to(sv::Space& s)
	{
		const u32 me = p_.self();
		CoreTlb& c = p_.core_tlb(me);
		if (flush_mode_) {
			auto* old = reinterpret_cast<sv::Space*>(c.loaded_space);
			old = old == &s ? nullptr : old;
			if (kFlaws.clear_mark_first && old) {
				(void)W::fetch_and(&old->cores, ~bit(me), Order::release);
			}
			(void)join(me, s);
			p_.switch_space(s.root_pa, 0, false);
			p_.tlb_flush_all(); // covers the join fence too
			if (!kFlaws.clear_mark_first && old) {
				// After the flush, and release: who sees the bit clear sees it done.
				(void)W::fetch_and(&old->cores, ~bit(me), Order::release);
			}
			loaded(c, s);
			return;
		}
		u64 a = ld(&s.asid);
		const u64 old = ld(&c.active_asid);
		if (a != 0 && same_gen(a, generation()) && old != 0 && publish(c, old, a)) {
			p_.switch_space(s.root_pa, asid_number(a), join(me, s)); // the fast path
			loaded(c, s);
			return;
		}
		p_.lock();
		a = ld(&s.asid);
		if (a == 0 || !same_gen(a, generation())) {
			a = new_asid(s);
		}
		st(&c.active_asid, a);
		p_.unlock();
		p_.switch_space(s.root_pa, asid_number(a), join(me, s));
		loaded(c, s);
	}

	// Nothing to do when `s` is the space this core has loaded.
	void enter_space(sv::Space& s)
	{
		if (p_.core_tlb(p_.self()).loaded_space != reinterpret_cast<u64>(&s)) {
			switch_to(s);
		}
	}

	// §4.6, after the teardown shootdown: no core holds the space's entries any more.
	void free_asid(sv::Space& s)
	{
		p_.lock();
		const u64 a = ld(&s.asid);
		if (a != 0 && same_gen(a, generation()) && asid_number(a) != 0) {
			clear_bit(asid_number(a));
		}
		st(&s.asid, 0);
		p_.unlock();
	}

	// §4.5: every core that may hold what the batch removed has fenced it on return.
	void flush(sv::Gather& g)
	{
		if (g.empty()) {
			return;
		}
		const u32 me = p_.self();
		// A fence by address reaches no cached pointer to a table (T3).
		const bool all = g.all || (g.n_table_frames != 0 && !kFlaws.tables_by_address);
		const u32 flags = (all ? ShootAllAsid : 0u) | (g.icache ? ShootIcache : 0u);
		if (!kFlaws.read_mask_plainly) {
			W::fence(Order::seq_cst); // the PTE stores before `cores` (pairs with join's fence)
		}
		if (!g.space) { // kernel mappings: every started core, by address with no ASID
			p_.tlb_flush_global(g.va, g.n, all);
			if (g.icache) {
				p_.icache_sync_local();
			}
			shoot(p_.started() & ~bit(me), flags | ShootGlobal, 0, 0, nullptr, g.va, g.n);
			return;
		}
		// Acquire, before the number: a core whose bit shows runs the number read next, or an
		// older one whose entries the rollover flushed.
		const u64 cores = W::load(&g.space->cores, Order::acquire);
		const u16 n = number_of(*g.space);
		if (cores & bit(me)) {
			p_.tlb_flush(n, g.va, g.n, all);
		}
		if (g.icache) {
			p_.icache_sync_local();
		}
		shoot(cores & p_.started() & ~bit(me), flags, n, 0, g.space, g.va, g.n);
	}

	// Every kernel translation, on every started core: what a large leaf's end needs, which may be
	// cached in pieces.
	void flush_kernel()
	{
		const u32 me = p_.self();
		W::fence(Order::seq_cst);
		p_.tlb_flush_global(nullptr, 0, true);
		shoot(p_.started() & ~bit(me), unsigned{ShootAllAsid} | ShootGlobal, 0, 0, nullptr, nullptr,
		      0);
	}

	// Ends one step of unmap or protect: the flush, then what the step emptied. Nothing is freed
	// before every target answered (T1, T3). `free_leaf` takes a sv::frame_entry.
	template <class Alloc, class FreeLeaf>
	void finish(sv::Gather& g, Alloc& al, u32 domain, FreeLeaf free_leaf)
	{
		const auto release = [&] {
			sv::release_tables(g, al, domain);
			for (u32 i = 0; i < g.n_leaf_frames; i++) {
				free_leaf(g.leaf_frames[i]);
			}
			g.n_leaf_frames = 0;
		};
		if (kFlaws.free_before_flush) {
			release();
			g.all = true;
		}
		flush(g);
		release();
		g.n = 0;
		g.all = false;
		g.icache = false;
	}

	// §4.8 steps 1 and 3, for a space nothing maps in or runs in any more: every core leaves its
	// root and drops its entries, and its number is free. The root may then be freed.
	void teardown(sv::Space& s)
	{
		const u32 me = p_.self();
		CoreTlb& c = p_.core_tlb(me);
		W::fence(Order::seq_cst);
		const u64 cores = W::load(&s.cores, Order::acquire);
		const u16 n = number_of(s);
		leave(c, s.root_pa);
		if (cores & bit(me)) {
			p_.tlb_flush(n, nullptr, 0, true);
		}
		shoot(cores & p_.started() & ~bit(me), ShootAllAsid | ShootLeaveRoot, n, s.root_pa, &s,
		      nullptr, 0);
		st(&s.cores, 0);
		free_asid(s);
	}

	// §4.7: this core's part of every request that waits for it. Called from the IPI, from every
	// spin, and before the core sleeps or returns to user mode.
	void answer_remote()
	{
		const u32 me = p_.self();
		CoreTlb& c = p_.core_tlb(me);
		if (ld(&c.shoot_in) == 0) {
			return;
		}
		answering(true);
		for (u64 m = W::exchange(&c.shoot_in, 0, Order::acquire); m != 0; m &= m - 1) {
			const u32 i = u32(__builtin_ctzll(m));
			ShootReq& r = p_.req(i);
			const u32 flags = W::load32(&r.flags, Order::relaxed);
			const u32 n = W::load32(&r.n, Order::relaxed);
			const bool all = (flags & ShootAllAsid) != 0;
			if (flags & ShootLeaveRoot) {
				leave(c, ld(&r.root_pa));
			}
			if (flags & ShootFlushAll) {
				p_.tlb_flush_all();
			} else if (flags & ShootGlobal) {
				p_.tlb_flush_global(r.va, n, all);
			} else if (all || n != 0) {
				p_.tlb_flush(u16(ld(&r.asid)), r.va, n, all);
				const u64 space = ld(&r.space);
				if (all && c.loaded_space != space) { // after the fence, never before
					(void)W::fetch_and(&reinterpret_cast<sv::Space*>(space)->cores, ~bit(me),
					                   Order::release);
				}
			}
			if (flags & ShootIcache) {
				p_.icache_sync_local();
			}
			c.answered++;
			// Release: the initiator that reads 0 sees the fences done. `r` is its again.
			(void)W::fetch_add32(&r.pending, ~u32{0}, Order::release);
			p_.answered(i);
		}
		answering(false);
	}

	// §4.4: a fault whose PTE now allows the access is a stale "invalid" or weaker entry on this
	// core: fence locally and retry. False: a real fault for LLD-02.4.
	template <class Phys> bool fix_spurious(sv::Space& s, Phys& ph, u64 va, bool write, bool exec)
	{
		const sv::Translation t = sv::translate(s, ph, va);
		if (!t.ok || !(t.pte & PTE_U)) {
			return false;
		}
		if ((write && !(t.pte & PTE_W)) || (exec && !(t.pte & PTE_X)) ||
		    (!write && !exec && !(t.pte & PTE_R))) {
			return false;
		}
		const u64 page = va & ~(PAGE_SIZE - 1);
		p_.tlb_flush(number_of(s), &page, 1, false);
		p_.core_tlb(p_.self()).spurious++;
		return true;
	}

  private:
	static constexpr u64 PTE_U = crucible::PTE_U, PTE_W = crucible::PTE_W, PTE_X = crucible::PTE_X,
	                     PTE_R = crucible::PTE_R, PAGE_SIZE = crucible::PAGE_SIZE;
	// For a test's control, which fences for others only: a platform may ask to be told.
	void answering(bool on)
	{
		if constexpr (requires { p_.answering(on); }) {
			p_.answering(on);
		}
	}
	static constexpr u64 bit(u32 core) { return u64(1) << core; }

	u16 number_of(const sv::Space& s) const
	{
		return flush_mode_ ? u16{0} : asid_number(ld(&s.asid));
	}

	// The fast path's claim on `active_asid`: it fails if a rollover took the word meanwhile, as an
	// exchange would not (LLD-01.3 A-4).
	static bool publish(CoreTlb& c, u64 old, u64 a)
	{
		if constexpr (kFlaws.exchange_active) {
			(void)W::exchange(&c.active_asid, a, Order::relaxed);
			return true;
		}
		return W::cas(&c.active_asid, old, a, Order::relaxed);
	}

	void leave(CoreTlb& c, u64 root)
	{
		if (c.loaded_root == root && c.loaded_space != 0) {
			c.loaded_root = p_.leave_root();
			c.loaded_space = 0;
			st(&c.active_asid, 0); // the next switch takes the slow path
		}
	}

	// §4.7: sends one request and waits for every answer, answering others meanwhile, so two cores
	// that shoot each other both go on.
	void shoot(u64 targets, u32 flags, u64 asid, u64 root, const sv::Space* space, const u64* va,
	           u32 n)
	{
		if (targets == 0) {
			return;
		}
		const u32 me = p_.self();
		ShootReq& r = p_.req(me);
		W::store32(&r.flags, flags, Order::relaxed);
		st(&r.asid, asid);
		st(&r.root_pa, root);
		st(&r.space, reinterpret_cast<u64>(space));
		n = (flags & ShootAllAsid) ? 0 : n;
		W::store32(&r.n, n, Order::relaxed);
		for (u32 i = 0; i < n; i++) {
			st(&r.va[i], va[i]);
		}
		W::store32(&r.pending, u32(__builtin_popcountll(targets)), Order::relaxed);
		for (u64 m = targets; m != 0; m &= m - 1) {
			(void)W::fetch_or(&p_.core_tlb(u32(__builtin_ctzll(m))).shoot_in, bit(me),
			                  Order::release);
		}
		p_.send_ipi(targets, flags == ShootIcache);
		p_.core_tlb(me).sent++;
		const u64 began = p_.wait_begin();
		while (W::load32(&r.pending, Order::acquire) != 0) {
			answer_remote();
			p_.wait_step(began, targets);
		}
	}

	void loaded(CoreTlb& c, sv::Space& s)
	{
		c.loaded_root = s.root_pa;
		c.loaded_space = reinterpret_cast<u64>(&s);
	}

	// Before the satp write: true when this core joined (switch_space then fences the ASID).
	bool join(u32 me, sv::Space& s)
	{
		if (ld(&s.cores) & bit(me)) {
			return false;
		}
		(void)W::fetch_or(&s.cores, bit(me), Order::release); // with the space's number
		W::fence(Order::seq_cst);                             // pairs with flush()'s fence (Dekker)
		p_.icache_sync_local(); // code mapped before now was synced on the cores then in the mask
		return true;
	}

	u64 numbers() const { return u64(1) << bits_; }
	bool test_bit(u64 n) const { return ld(&map_[n / 64]) >> (n % 64) & 1; }
	void set_bit(u64 n) { st(&map_[n / 64], ld(&map_[n / 64]) | u64(1) << (n % 64)); }
	void clear_bit(u64 n) { st(&map_[n / 64], ld(&map_[n / 64]) & ~(u64(1) << (n % 64))); }

	void clear_map()
	{
		for (u64& w : map_) {
			st(&w, 0);
		}
		st(&map_[0], 1); // ASID_KERNEL
	}

	// Under the lock.
	u64 new_asid(sv::Space& s)
	{
		const u64 gen = generation();
		const u64 a = ld(&s.asid);
		if (a != 0) { // step 1: a number some core kept across a rollover stays the space's
			// On every core that kept it: one left with the old word would keep a number, at the
			// next rollover, that the space itself no longer answers to.
			const u64 keep = gen | asid_number(a);
			bool kept = false;
			for (u64 m = p_.started(); m != 0; m &= m - 1) {
				CoreTlb& c = p_.core_tlb(u32(__builtin_ctzll(m)));
				if (ld(&c.reserved_asid) == a) {
					st(&c.reserved_asid, keep);
					kept = true;
#ifdef KAOS_ASID_FLAW_RESERVE_ONE
					break;
#endif
				}
			}
			if (kept) {
				st(&s.asid, keep);
				return keep;
			}
		}
		u64 n = take_number();
		if (n == 0) { // step 3: the map is full
			rollover();
			n = take_number();
		}
		const u64 word = generation() | n;
		st(&s.asid, word);
		st(&s.cores, 0); // no core holds entries of n in this generation
		return word;
	}

	u64 take_number()
	{
		const u64 from = ld(&cursor_);
		for (u64 i = 0; i < numbers(); i++) {
			const u64 n = (from + i) % numbers();
			if (n != 0 && !test_bit(n)) {
				set_bit(n);
				st(&cursor_, n + 1);
				return n;
			}
		}
		return 0;
	}

	// Eager, so no core holds an entry of a past generation at any instant (T4): a flush then
	// needs the space's present number alone. Under the lock.
	void rollover()
	{
		rollovers_++;
		st(&gen_, ld(&gen_) + ASID_GEN_ONE);
		clear_map();
		const u64 started = p_.started();
		for (u64 m = started; m != 0; m &= m - 1) {
			CoreTlb& c = p_.core_tlb(u32(__builtin_ctzll(m)));
			u64 r = W::exchange(&c.active_asid, 0, Order::relaxed);
#ifndef KAOS_ASID_FLAW_NO_RESERVE
			if (r == 0) {
				r = ld(&c.reserved_asid);
			}
			st(&c.reserved_asid, r);
			if (r) {
				set_bit(asid_number(r));
			}
#else
			(void)r; // the control of asid_rollover: no number kept across the rollover
			st(&c.reserved_asid, 0);
#endif
		}
		shoot(started & ~bit(p_.self()), ShootFlushAll, 0, 0, nullptr, nullptr, 0);
		p_.tlb_flush_all();
	}

	P& p_;
	u32 bits_ = 0;
	bool flush_mode_ = true;
	u64 gen_ = ASID_GEN_ONE;
	u64 cursor_ = 1;
	u64 rollovers_ = 0;
	u64 map_[MAP_WORDS] = {};
};

} // namespace kaos::core::mm
