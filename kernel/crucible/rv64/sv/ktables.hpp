// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel's permanent tables (LLD-01.5 §2.2, §4.2, §4.8; LLD-01.1 §2.2, §4.6 steps 5-6): the
// upper-half mappings made at boot, the direct map first. Portable, no assembly: a table is
// reached through `Phys::table(pa)` and a new one comes zeroed from `Phys::take_table()`, so the
// kernel runs this over its boot window and then the direct map, and ktables_test over an array.
//
// THE ROOT. Under Sv39 the root is g_kernel_root and the upper half is its entries 256-511.
// Under Sv48 the root is an L3 table whose entry 511 is g_kernel_root used as the L2 table, so
// every region but the direct map has one address in both modes; the Sv48 direct map also uses
// L3 entries 509 and 510. The walk is the same for both: it starts at the root's level.
//
// LEAVES are the largest the alignment of both addresses and the length allow, up to the caller's
// limit: 1 GiB (level 2) for the direct map, never 512 GiB. Every kernel leaf has G, A and D set
// (LLD-01.1 §2.1). A new table is linked with a release store, after its zeroes (LLD-01.5
// §4.2). A valid entry in the way is a conflict: boot mappings never overlap.
//
// THE UPPER HALF IS FIXED once sealed (LLD-01.5 §4.8): a write to a root entry 256-511 after the
// seal is refused. Below the root, kernel mappings may still change.
#pragma once

#include "../layout.hpp"

#include <concepts>
#include <cstdint>

namespace kaos::crucible::sv {

inline constexpr u32 kPtes = 512;
inline constexpr u64 kPteLeafMask = PTE_R | PTE_W | PTE_X;

constexpr u64 level_size(u8 level)
{
	return u64{1} << (12 + 9u * level);
}
constexpr u32 level_index(u64 va, u8 level)
{
	return u32((va >> (12 + 9u * level)) & 511);
}
constexpr bool is_valid(u64 pte)
{
	return pte & PTE_V;
}
constexpr bool is_leaf(u64 pte)
{
	return (pte & kPteLeafMask) != 0;
}

enum class KStatus : u8 { ok, no_memory, conflict, bad_range, sealed };

struct KRoot {
	u64 root_pa{};       // Sv39: g_kernel_root; Sv48: the L3 root
	u8 levels{};         // 3 or 4
	bool sealed = false; // the upper half's root entries are fixed (§4.8)
};

// Phys: `u64* table(u64 pa)` (the table frame, writable), `u64 take_table()` (a zeroed frame's
// physical address, 0 if none).
template <class Phys>
concept KernelPhys = requires(Phys& p, u64 pa) {
	{ p.table(pa) } -> std::same_as<u64*>;
	{ p.take_table() } -> std::same_as<u64>;
};

namespace detail {

inline void store_release(u64* p, u64 v)
{
	__atomic_store_n(p, v, __ATOMIC_RELEASE);
}
inline u64 load_acquire(const u64* p)
{
	return __atomic_load_n(p, __ATOMIC_ACQUIRE);
}

// The entry for `va` at `level`, making the tables above it. nullptr with `st` set if a table
// could not be had, a leaf is in the way, or a root entry would change after the seal.
template <KernelPhys Phys> u64* entry(const KRoot& r, Phys& ph, u64 va, u8 level, KStatus& st)
{
	u64 table_pa = r.root_pa;
	for (u8 l = u8(r.levels - 1);; l--) {
		u64* p = ph.table(table_pa) + level_index(va, l);
		if (l == level) {
			return p;
		}
		const u64 e = load_acquire(p);
		if (!is_valid(e)) {
			if (l == r.levels - 1 && r.sealed) {
				st = KStatus::sealed;
				return nullptr;
			}
			const u64 t = ph.take_table();
			if (t == 0) {
				st = KStatus::no_memory;
				return nullptr;
			}
			store_release(p, pte_table(t)); // no walker reaches it before its zeroes
			table_pa = t;
		} else if (is_leaf(e)) {
			st = KStatus::conflict;
			return nullptr;
		} else {
			table_pa = pte_pa(e);
		}
	}
}

} // namespace detail

// Maps [va, va + len) to [pa, pa + len) with the leaf bits `perm` (a PTE_KERN_* value), in leaves
// of at most `level_size(max_level)`. Addresses and length 4 KiB aligned. On a failure the leaves
// already stored stay: a boot failure panics.
template <KernelPhys Phys>
KStatus kmap(const KRoot& r, Phys& ph, u64 va, u64 pa, u64 len, u64 perm, u8 max_level = 2)
{
	if (((va | pa | len) & (PAGE_SIZE - 1)) || len == 0 || va + len - 1 < va) {
		return KStatus::bad_range;
	}
	if (max_level > 2) {
		max_level = 2;
	}
	KStatus st = KStatus::ok;
	while (len) {
		u8 level = max_level;
#ifndef KAOS_KTABLES_FLAW_UNALIGNED_LEAF
		while (level > 0 && (((va | pa) & (level_size(level) - 1)) || len < level_size(level))) {
			level--;
		}
#else
		// The control of ktables_test: a large leaf whenever the length allows.
		while (level > 0 && ((va & (level_size(level) - 1)) || len < level_size(level))) {
			level--;
		}
#endif
		u64* p = detail::entry(r, ph, va, level, st);
		if (!p) {
			return st;
		}
		if (level == r.levels - 1 && r.sealed) {
			return KStatus::sealed;
		}
		if (is_valid(*p)) {
			return KStatus::conflict;
		}
		*p = pte_leaf(pa & ~(level_size(level) - 1), perm);
		va += level_size(level);
		pa += level_size(level);
		len -= level_size(level);
	}
	return KStatus::ok;
}

// Makes the tables above `level` for `va` (a region's tables made before the upper half is
// sealed, so later mappings in it never touch the root).
template <KernelPhys Phys> KStatus klink(const KRoot& r, Phys& ph, u64 va, u8 level)
{
	KStatus st = KStatus::ok;
	return detail::entry(r, ph, va, level, st) ? KStatus::ok : st;
}

// A software walk: the leaf that maps `va`, for checks and the boot self-test.
struct KTranslation {
	u64 pa; // 0 with ok false
	u64 pte;
	u8 level;
	bool ok;
};
template <KernelPhys Phys> KTranslation ktranslate(const KRoot& r, Phys& ph, u64 va)
{
	u64 table_pa = r.root_pa;
	for (u8 l = u8(r.levels - 1);; l--) {
		const u64 e = detail::load_acquire(ph.table(table_pa) + level_index(va, l));
		if (!is_valid(e)) {
			return {0, e, l, false};
		}
		if (is_leaf(e)) {
			return {pte_pa(e) + (va & (level_size(l) - 1)), e, l, true};
		}
		if (l == 0) {
			return {0, e, l, false}; // a table pointer at level 0 is reserved
		}
		table_pa = pte_pa(e);
	}
}

// ---- The direct map with holes (LLD-01.5 §5.2, for LLD-02.4 §4.6) -------------------------------

// Takes the 2 MiB at `va` out of the direct map. A 1 GiB leaf over it becomes 512 of 2 MiB first,
// which needs a table from `ph`. The caller then flushes every core's TLB, all of it: a large leaf
// may be cached in pieces. conflict: `va` is not mapped, or in smaller leaves. sealed: the leaf is
// an entry of the root, which every user root has a copy of (Sv39, whose direct map is therefore
// made of 2 MiB leaves).
template <KernelPhys Phys> KStatus dmap_remove_block(const KRoot& r, Phys& ph, u64 va)
{
	constexpr u8 kBlock = 1, kSplit = 2;
	if ((va & (level_size(kBlock) - 1)) != 0) {
		return KStatus::bad_range;
	}
	u64 table_pa = r.root_pa;
	for (u8 l = u8(r.levels - 1);; l--) {
		u64* p = ph.table(table_pa) + level_index(va, l);
		u64 e = detail::load_acquire(p);
		if (!is_valid(e)) {
			return KStatus::conflict;
		}
		if (l == kBlock) {
			if (!is_leaf(e)) {
				return KStatus::conflict;
			}
			detail::store_release(p, 0);
			return KStatus::ok;
		}
		if (is_leaf(e)) {
			if (l != kSplit) {
				return KStatus::conflict;
			}
			if (l == r.levels - 1 && r.sealed) {
				return KStatus::sealed;
			}
			const u64 t = ph.take_table();
			if (t == 0) {
				return KStatus::no_memory;
			}
			u64* below = ph.table(t);
			for (u32 i = 0; i < kPtes; i++) {
#ifndef KAOS_KTABLES_FLAW_SPLIT
				below[i] = pte_leaf(pte_pa(e) + i * level_size(kBlock), e & ~PTE_PPN_MASK);
#else
				below[i] = e; // the control of dmap_block: all of them lead to the first
#endif
			}
			e = pte_table(t);
			detail::store_release(p, e); // the same translations, by one more step
		}
		table_pa = pte_pa(e);
	}
}

// Puts it back. The caller flushes again: a core may have cached that nothing was there.
template <KernelPhys Phys>
KStatus dmap_restore_block(const KRoot& r, Phys& ph, u64 va, u64 pa, u64 perm)
{
	return kmap(r, ph, va, pa, level_size(1), perm, 1);
}

// The direct map's ranges: RAM (aligned inward to pages) minus the no-map reservations (aligned
// outward), sorted, merged where they touch. `n` in/out; false if `out` is too small.
struct PaRange {
	u64 base, size;
};
inline bool dmap_ranges(const PaRange* ram, u32 n_ram, const PaRange* nomap, u32 n_nomap,
                        PaRange* out, u32& n_out)
{
	const u32 cap = n_out;
	n_out = 0;
	auto push = [&](u64 lo, u64 hi) {
		if (hi <= lo) {
			return true;
		}
		if (n_out && out[n_out - 1].base + out[n_out - 1].size == lo) {
			out[n_out - 1].size += hi - lo;
			return true;
		}
		if (n_out == cap) {
			return false;
		}
		out[n_out++] = {lo, hi - lo};
		return true;
	};
	// RAM in address order (selection; n is small).
	bool used[64] = {};
	if (n_ram > 64) {
		return false;
	}
	for (u32 k = 0; k < n_ram; k++) {
		u32 best = n_ram;
		for (u32 i = 0; i < n_ram; i++) {
			if (!used[i] && (best == n_ram || ram[i].base < ram[best].base)) {
				best = i;
			}
		}
		used[best] = true;
		u64 lo = (ram[best].base + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
		const u64 hi = (ram[best].base + ram[best].size) & ~(PAGE_SIZE - 1);
		while (lo < hi) {
			// The no-map range overlapping [lo, hi) that starts first.
			u64 cut_lo = hi, cut_hi = hi;
			for (u32 j = 0; j < n_nomap; j++) {
				if (nomap[j].size == 0) {
					continue;
				}
				u64 a = nomap[j].base & ~(PAGE_SIZE - 1);
				const u64 b = (nomap[j].base + nomap[j].size + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
				if (b <= lo || a >= hi) {
					continue;
				}
				if (a < lo) {
					a = lo;
				}
				if (a < cut_lo) {
					cut_lo = a;
					cut_hi = b;
				}
			}
			if (!push(lo, cut_lo)) {
				return false;
			}
			lo = cut_hi;
		}
	}
	return true;
}

} // namespace kaos::crucible::sv
