// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// User address spaces' tables (LLD-01.5 §2.3, §3.1, §3.4, §4.2-§4.4, §4.8, §5.2): the PTE
// encoding, `Space`, the `Gather` of one batch of changes, and map, unmap, protect and translate
// with 2 MiB leaves where the alignment allows. Portable, no assembly: tables are reached through
// `Phys::table(pa)` and come from `Alloc::take(domain)` (zeroed, charged), so the kernel runs it
// over the direct map and Crucible-Host over its fake RAM, where the hardware model walks the
// same bytes.
//
// Every function runs with the domain lock held (§7). PTEs are read with acquire loads and
// changed with release stores (a link) or relaxed exchanges (a valid leaf), so a walker on another
// hart never sees a table before its zeroes, and the code acts on the value the hardware last
// saw. No fence here: `Gather` records what a flush must cover (§4.5).
//
// KAOS_SV_FLAW_* build the host tests' controls (LLD-01.5 §8).
#pragma once

#include "ktables.hpp"

#include <cstddef>
#include <cstdint>
#include <kaos/sync/order.hpp>

namespace kaos::crucible::sv {

// ---- §2.3 -------------------------------------------------------------------------------------
enum Prot : u8 { ProtR = 1, ProtW = 2, ProtX = 4 };
inline constexpr unsigned PROT_ALL = 7u; // R | W | X, unsigned for the bit tests
enum class Attr : u8 { Cached, WriteCombine, Uncached, Device }; // LLD-01.3 §2.4
inline constexpr unsigned PTE_PBMT_SHIFT = 61;
#ifndef KAOS_SV_FLAW_PBMT_SWAP
inline constexpr u64 PBMT_PMA = 0, PBMT_NC = 1, PBMT_IO = 2;
#else
inline constexpr u64 PBMT_PMA = 0, PBMT_NC = 2, PBMT_IO = 1; // the control of sv_encode
#endif
inline constexpr u64 PTE_PBMT_MASK = u64(3) << PTE_PBMT_SHIFT;
inline constexpr u64 PTE_RESERVED_MASK = u64(0x7F) << 54;
inline constexpr u64 PTE_N = u64(1) << 63;

enum class Status : u8 { ok, conflict, no_memory, unsupported, invalid };

struct Encoded {
	Status st;
	u64 bits; // every leaf bit but the PPN
};

// A leaf's bits. User leaves carry U and never G; kernel leaves G and never U. Every leaf has A,
// and D when writable (§4.4). W implies R; execute-only is allowed.
constexpr Encoded encode(u8 prot, Attr attr, bool user, bool svpbmt)
{
	if ((prot & PROT_ALL) == 0 || (prot & ~PROT_ALL) != 0) {
		return {Status::invalid, 0};
	}
	u64 b = PTE_V | PTE_A;
	if (prot & unsigned{ProtR | ProtW}) {
		b |= PTE_R;
	}
	if (prot & ProtW) {
		b |= PTE_W | PTE_D;
	}
	if (prot & ProtX) {
		b |= PTE_X;
	}
	b |= user ? PTE_U : PTE_G;
	u64 pbmt = PBMT_PMA;
	switch (attr) {
	case Attr::Cached:
		break;
	case Attr::WriteCombine:
	case Attr::Uncached:
		if (!svpbmt) {
			return {Status::unsupported, 0};
		}
		pbmt = PBMT_NC;
		break;
	case Attr::Device:
		pbmt = svpbmt ? PBMT_IO : PBMT_PMA;
		break;
	}
	return {Status::ok, b | (pbmt << PTE_PBMT_SHIFT)};
}

// ---- §3.1 -------------------------------------------------------------------------------------
struct Space {
	u64 root_pa;
	u64 asid;  // atomic: generation << 16 | number; 0 = never assigned
	u64 cores; // atomic CoreMask: cores that may hold this space's entries under its number
	u32 domain;
	u8 levels; // 3 or 4
	u8 pad_[3];
	u64 tables; // table frames held, the root included
	u64 leaves; // valid leaves
	u64 reserved_[2];
};
static_assert(sizeof(Space) == 64 && offsetof(Space, cores) == 16 && offsetof(Space, tables) == 32);

// ---- §2.4, §3.4 -------------------------------------------------------------------------------
inline constexpr u32 SHOOT_RANGE_MAX = 64;
inline constexpr u32 UNMAP_STEP_LEAVES = 512;
inline constexpr u32 GATHER_TABLES_MAX = 8; // a step of 512 leaves empties at most a few tables

// A leaf frame the batch removed: its PA and leaf level (0 or 1) in the low bits; LLD-02.4 drops
// the references after the flush.
constexpr u64 frame_entry(u64 pa, u8 level)
{
	return pa | level;
}

// The arrays are written before they are read, below n, n_leaf_frames and n_table_frames; zeroing
// 4.6 KiB per unmap step buys nothing.
// NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
struct Gather {
	Space* space = nullptr; // null: kernel mappings
	u32 n = 0;              // VAs recorded
	bool all = false;       // n overflowed, or a table was unlinked
	bool icache = false;    // an executable leaf changed (LLD-01.3)
	u64 va[SHOOT_RANGE_MAX];
	u32 n_leaf_frames = 0;
	u32 n_table_frames = 0;
	u64 leaf_frames[UNMAP_STEP_LEAVES];
	u64 table_frames[GATHER_TABLES_MAX];

	void record(u64 v)
	{
		if (n < SHOOT_RANGE_MAX) {
			va[n++] = v;
		} else {
			all = true;
		}
	}
	bool empty() const { return n == 0 && !all && n_table_frames == 0; }
};

// Phys: `u64* table(u64 pa)`. Alloc: `u64 take(u32 domain)` (a zeroed frame's PA, 0 when the
// budget refuses) and `void give(u32 domain, u64 pa)` (only from release()).
template <class A>
concept TableAlloc = requires(A a, u32 d, u64 pa) {
	{ a.take(d) } -> std::same_as<u64>;
	{ a.give(d, pa) } -> std::same_as<void>;
};
template <class P>
concept TablePhys = requires(P p, u64 pa) {
	{ p.table(pa) } -> std::same_as<u64*>;
};

inline constexpr u32 MAP_NO_LARGE = 1;

// The user window: [USER_BASE, 2^38) under Sv39, [USER_BASE, 2^47) under Sv48.
constexpr u64 user_top(u8 levels)
{
	return levels == 4 ? u64(1) << 47 : u64(1) << 38;
}
constexpr bool user_range(const Space& s, u64 va, u64 len)
{
	return ((va | len) & (PAGE_SIZE - 1)) == 0 && len != 0 && va >= layout::USER_BASE &&
	       va <= user_top(s.levels) && len <= user_top(s.levels) - va;
}

constexpr u32 level_index_of(u64 va, u8 level)
{
#ifndef KAOS_SV_FLAW_INDEX
	return level_index(va, level);
#else
	return u32((va >> (12 + 9u * (level + 1u))) & 511); // the control of sv_walk_golden
#endif
}

namespace detail {
inline u64 load(const u64* p)
{
	return __atomic_load_n(p, __ATOMIC_ACQUIRE);
}
struct TableStores {
	static void store(u64* p, u64 v, sync::Order) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }
};
// The pointer to a table goes in after everything the table holds (§4.2). `W`: tlb.order's.
template <class W = TableStores> void link(u64* p, u64 v)
{
	W::store(p, v, sync::Order::release);
}
inline u64 swap(u64* p, u64 v)
{
	return __atomic_exchange_n(p, v, __ATOMIC_RELAXED);
}
inline constexpr u64 kPermBits = PTE_R | PTE_W | PTE_X;
} // namespace detail

// ---- §4.8: create, the upper half -------------------------------------------------------------

// The root: entries 0-255 zero, 256-511 the kernel root's (Sv39: 256-511 of g_kernel_root;
// Sv48: the L3 root's, of which 509-511 are set).
template <TablePhys Phys, TableAlloc Alloc>
Status space_init(Space& s, Phys& ph, Alloc& al, const KRoot& kernel, u32 domain)
{
	s = Space{};
	s.domain = domain;
	s.levels = kernel.levels;
	const u64 root = al.take(domain);
	if (root == 0) {
		return Status::no_memory;
	}
	u64* r = ph.table(root);
	const u64* k = ph.table(kernel.root_pa);
#ifndef KAOS_SV_FLAW_SKIP_511
	for (u32 i = 256; i < kPtes; i++) {
		r[i] = k[i];
	}
#else
	for (u32 i = 256; i < kPtes - 1; i++) {
		r[i] = k[i]; // the control of sv_upper_half
	}
#endif
	s.root_pa = root;
	s.tables = 1;
	return Status::ok;
}

// The first kernel entry of the user root that differs from the kernel root's, or kPtes.
template <TablePhys Phys> u32 upper_half_mismatch(const Space& s, Phys& ph, const KRoot& kernel)
{
	const u64* r = ph.table(s.root_pa);
	const u64* k = ph.table(kernel.root_pa);
	for (u32 i = 256; i < kPtes; i++) {
		if (r[i] != k[i]) {
			return i;
		}
	}
	return kPtes;
}

// ---- §4.2: the walk ----------------------------------------------------------------------------

struct Slot {
	u64* p; // the PTE for va at `level`
	u8 level;
	Status st;
};

// The PTE for `va` at level `stop`, making missing tables with `al` when given. A leaf above
// `stop` is a conflict; a missing table without `al` is `invalid` (nothing there).
template <TablePhys Phys, TableAlloc Alloc>
Slot walk(Space& s, Phys& ph, u64 va, u8 stop, Alloc* al)
{
	u64 table = s.root_pa;
	for (u8 l = u8(s.levels - 1);; l--) {
		u64* p = ph.table(table) + level_index_of(va, l);
		if (l <= stop) { // no space has fewer levels: equal
			return {p, l, Status::ok};
		}
		const u64 e = detail::load(p);
		if (!is_valid(e)) {
			if (!al) {
				return {p, l, Status::invalid};
			}
			const u64 t = al->take(s.domain);
			if (t == 0) {
				return {nullptr, l, Status::no_memory};
			}
			detail::link(p, pte_table(t)); // after the table's zeroes (§4.2)
			s.tables++;
			table = t;
		} else if (is_leaf(e)) {
			return {p, l, Status::conflict};
		} else {
			table = pte_pa(e);
		}
	}
}

// ---- §4.3: map
// -----------------------------------------------------------------------------------

namespace detail {
// The level a map step at va uses: 2 MiB when va and pa are aligned, 2 MiB remain, large leaves
// are allowed and the level-1 slot is invalid (no table there yet).
template <TablePhys Phys>
u8 map_level(Space& s, Phys& ph, u64 va, [[maybe_unused]] u64 pa, u64 left, u32 flags)
{
	const u64 big = level_size(1);
#ifndef KAOS_SV_FLAW_LARGE_UNALIGNED
	if ((flags & MAP_NO_LARGE) || ((va | pa) & (big - 1)) || left < big) {
		return 0;
	}
#else
	if ((flags & MAP_NO_LARGE) || (va & (big - 1)) || left < big) {
		return 0; // the control
	}
#endif
	struct NoAlloc {
		u64 take(u32) { return 0; }
		void give(u32, u64) {}
	};
	const Slot sl = walk<Phys, NoAlloc>(s, ph, va, 1, nullptr);
	if (sl.st == Status::invalid) {
		return 1; // no table above yet: pass 1 makes it, not an L0
	}
	return (sl.st == Status::ok && !is_valid(detail::load(sl.p))) ? 1 : 0;
}
} // namespace detail

// Maps one physically contiguous run. On failure no leaf was written (empty tables made in pass 1
// stay, charged, until the space dies: Q-LLD-01.5.2). No fence: invalid → valid needs none (§4.4).
template <TablePhys Phys, TableAlloc Alloc>
Status map(Space& s, Phys& ph, Alloc& al, u64 va, u64 pa, u64 len, u8 prot, Attr attr, u32 flags,
           bool svpbmt)
{
	if (!user_range(s, va, len) || (pa & (PAGE_SIZE - 1))) {
		return Status::invalid;
	}
	const Encoded e = encode(prot, attr, true, svpbmt);
	if (e.st != Status::ok) {
		return e.st;
	}
	for (int pass = 1; pass <= 2; pass++) {
		u64 v = va, p = pa, left = len;
		while (left) {
			const u8 level = detail::map_level(s, ph, v, p, left, flags);
			const Slot sl = walk(s, ph, v, level, &al);
			if (sl.st != Status::ok) {
				return sl.st;
			}
			if (pass == 1) {
				if (is_valid(detail::load(sl.p))) {
					return Status::conflict;
				}
			} else {
				__atomic_store_n(sl.p, pte_leaf(p, e.bits), __ATOMIC_RELAXED);
				s.leaves++;
			}
			v += level_size(level);
			p += level_size(level);
			left -= level_size(level);
		}
	}
	return Status::ok;
}

// ---- §4.3: translate
// ------------------------------------------------------------------------------

struct Translation {
	bool ok;
	u64 pa; // va's physical address
	u8 level;
	u64 pte;
};

template <TablePhys Phys> Translation translate(const Space& s, Phys& ph, u64 va)
{
	u64 table = s.root_pa;
	for (u8 l = u8(s.levels - 1);; l--) {
		const u64 e = detail::load(ph.table(table) + level_index_of(va, l));
		if (!is_valid(e)) {
			return {false, 0, l, e};
		}
		if (is_leaf(e)) {
			return {true, pte_pa(e) + (va & (level_size(l) - 1)), l, e};
		}
		if (l == 0) {
			return {false, 0, 0, e};
		}
		table = pte_pa(e);
	}
}

// ---- §4.3: unmap and protect
// ----------------------------------------------------------------------

struct StepResult {
	Status st;
	u64 next; // where the step stopped: va + len when the range is done
};

namespace detail {

// Replaces the 2 MiB leaf at *p (covering `va`'s 2 MiB) with a table of 512 4 KiB leaves with the
// same bits and consecutive PPNs, linked with release.
template <TablePhys Phys, TableAlloc Alloc> Status split(Space& s, Phys& ph, Alloc& al, u64* p)
{
	const u64 old = load(p);
	const u64 t = al.take(s.domain);
	if (t == 0) {
		return Status::no_memory;
	}
	u64* tab = ph.table(t);
	const u64 bits = old & ~PTE_PPN_MASK;
	for (u32 i = 0; i < kPtes; i++) {
		tab[i] = pte_leaf(pte_pa(old) + u64(i) * PAGE_SIZE, bits);
	}
	link(p, pte_table(t));
	s.tables++;
	s.leaves += kPtes - 1;
	return Status::ok;
}

enum class Op : u8 { unmap, protect, clean };

struct Walker {
	Op op;
	u64 lo, hi;
	u64 new_perm; // protect: the R, W, X and D bits wanted
	Gather* g;
	u32 budget;
	u64 stopped; // set when the budget ran out
};

// Processes [w.lo, w.hi) under the table at `table_pa` (level `level`, covering from `base`).
// Returns false when the budget ran out (w.stopped says where) or on an error (st).
template <TablePhys Phys, TableAlloc Alloc>
bool edit(Space& s, Phys& ph, Alloc& al, u64 table_pa, u8 level, u64 base, Walker& w, Status& st)
{
	const u64 size = level_size(level);
	u64* tab = ph.table(table_pa);
	u64 v = w.lo > base ? w.lo : base;
	v &= ~(size - 1);
	for (; v < w.hi && v < base + size * kPtes; v += size) {
		u64* p = tab + level_index_of(v, level);
		u64 e = load(p);
		if (!is_valid(e)) {
			continue;
		}
		const u64 from = w.lo > v ? w.lo : v, to = w.hi < v + size ? w.hi : v + size;
		const bool whole = from == v && to == v + size;
		if (is_leaf(e) && !whole) {
			if (level == 0) {
				continue; // cannot happen: 4 KiB granularity
			}
			st = split(s, ph, al, p);
			if (st != Status::ok) {
				return false;
			}
			e = load(p);
		}
		if (is_leaf(e)) {
			if (w.budget == 0) {
				w.stopped = v;
				return false;
			}
			w.budget--;
			if (w.op == Op::unmap) {
				const u64 old = swap(p, 0);
				w.g->record(v);
				w.g->leaf_frames[w.g->n_leaf_frames++] = frame_entry(pte_pa(old), level);
				if (old & PTE_X) {
					w.g->icache = true;
				}
				s.leaves--;
			} else if (w.op == Op::clean) {
				if (e & PTE_W) {
					(void)swap(p, e & ~(PTE_W | PTE_D));
					w.g->record(v);
				}
			} else {
				const u64 neu = (e & ~(kPermBits | PTE_D)) | w.new_perm;
				const u64 old = swap(p, neu);
				if (old & kPermBits & ~neu) {
					w.g->record(v); // a permission removed (§4.4)
				}
				if ((old ^ neu) & PTE_X) {
					w.g->icache = w.g->icache || (old & PTE_X);
				}
			}
			continue;
		}
		// A table: descend; unlink it when the range covered it whole (unmap only).
		if (!edit(s, ph, al, pte_pa(e), u8(level - 1), v, w, st)) {
			return false;
		}
		if (w.op == Op::unmap && whole) {
			if (w.g->n_table_frames == GATHER_TABLES_MAX) { // the batch is full: stop here
				w.stopped = v + size;
				return false;
			}
			const u64 old = swap(p, 0);
			w.g->table_frames[w.g->n_table_frames++] = pte_pa(old);
			w.g->all = true; // a fence by address does not reach a cached non-leaf entry (T3)
			s.tables--;
		}
	}
	return true;
}

template <TablePhys Phys, TableAlloc Alloc>
StepResult edit_range(Space& s, Phys& ph, Alloc& al, u64 va, u64 len, Walker w)
{
	if (!user_range(s, va, len)) {
		return {Status::invalid, va};
	}
	w.lo = va;
	w.hi = va + len;
	w.budget = UNMAP_STEP_LEAVES - w.g->n_leaf_frames;
	w.stopped = w.hi;
	Status st = Status::ok;
	const bool done = edit(s, ph, al, s.root_pa, u8(s.levels - 1), 0, w, st);
	if (st != Status::ok) {
		return {st, va};
	}
	return {Status::ok, done ? w.hi : w.stopped};
}

} // namespace detail

// Makes `va` a boundary between two leaves, so that no later unmap or protect up to it has to split
// one. `no_memory`: nothing changed.
template <TablePhys Phys, TableAlloc Alloc> Status cut(Space& s, Phys& ph, Alloc& al, u64 va)
{
	const Translation t = translate(s, ph, va);
	if (!t.ok || t.level == 0 || (va & (level_size(t.level) - 1)) == 0) {
		return Status::ok;
	}
	return detail::split(s, ph, al, walk<Phys, Alloc>(s, ph, va, t.level, nullptr).p);
}

// Unmaps at most UNMAP_STEP_LEAVES leaves of [va, va + len) into `g` (§4.3); the caller flushes
// `g` (§4.5) and, if `next` < va + len, continues from `next` in its next step. A 2 MiB leaf only
// partly inside is split first (`no_memory` if the table is refused: nothing changed for it).
template <TablePhys Phys, TableAlloc Alloc>
StepResult unmap(Space& s, Phys& ph, Alloc& al, u64 va, u64 len, Gather& g)
{
	g.space = &s;
	return detail::edit_range(s, ph, al, va, len, {detail::Op::unmap, 0, 0, 0, &g, 0, 0});
}

// Changes the permissions of every leaf in [va, va + len); a removed permission records the VA.
template <TablePhys Phys, TableAlloc Alloc>
StepResult protect(Space& s, Phys& ph, Alloc& al, u64 va, u64 len, u8 prot, Gather& g)
{
	g.space = &s;
	const Encoded e = encode(prot, Attr::Cached, true, false);
	if (e.st != Status::ok) {
		return {e.st, va};
	}
	return detail::edit_range(
	    s, ph, al, va, len,
	    {detail::Op::protect, 0, 0, e.bits & (detail::kPermBits | PTE_D), &g, 0, 0});
}

// LLD-02.4's SCAN: no leaf in [va, va + len) is writable any more, so the next store to each is
// a fault that the core can count. `D` goes with `W`, as in every leaf (§4.4); `A` stays: who
// wants to see the next use of a page unmaps it. Each leaf that changed records its VA.
template <TablePhys Phys, TableAlloc Alloc>
StepResult clear_ad(Space& s, Phys& ph, Alloc& al, u64 va, u64 len, Gather& g)
{
	g.space = &s;
	return detail::edit_range(s, ph, al, va, len, {detail::Op::clean, 0, 0, 0, &g, 0, 0});
}

// After the flush (§4.5): the emptied tables go back to the domain. The leaf frames are the
// caller's (LLD-02.4 drops their references).
template <TableAlloc Alloc> void release_tables(Gather& g, Alloc& al, u32 domain)
{
	for (u32 i = 0; i < g.n_table_frames; i++) {
		al.give(domain, g.table_frames[i]);
	}
	g.n_table_frames = 0;
}

namespace detail {
template <TablePhys Phys, TableAlloc Alloc>
void release_under(Space& s, Phys& ph, Alloc& al, u64 table, u8 level, u32 entries)
{
	for (u32 i = 0; i < entries; i++) {
		const u64 e = load(ph.table(table) + i);
		if (level != 0 && is_valid(e) && !is_leaf(e)) {
			release_under(s, ph, al, pte_pa(e), u8(level - 1), kPtes);
		}
	}
	al.give(s.domain, table);
	s.tables--;
}
} // namespace detail

// §4.8 step 2, after the unmap of the whole window and Tlb::teardown: the tables that are left
// and the root.
template <TablePhys Phys, TableAlloc Alloc> void release_space(Space& s, Phys& ph, Alloc& al)
{
	detail::release_under(s, ph, al, s.root_pa, u8(s.levels - 1), 256);
	s.root_pa = 0;
}

} // namespace kaos::crucible::sv
