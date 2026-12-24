// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The page index of a Memory (LLD-02.4 §3.4): a radix tree whose nodes are frames of 512 entries.
// Level 1 holds page frames, level L nodes of level L - 1; the root is at `height`. An entry is a
// frame number, 0 a hole. A page's entry may also have kSoftA and kSoftD (§4.19): they go with
// the page. All under the object's lock, but for drop_step, which is alone.
//
// `A` gives and takes the frames, charged to whom it knows: `Pfn take(bool zero)` (kNoPfn: none)
// and `void give(Pfn)` (the object's unit goes).
#pragma once

#include "kaos/memory/units.hpp"

namespace kaos::mem {

inline constexpr unsigned kFanoutBits = 9;
inline constexpr u32 kFanout = 1U << kFanoutBits;
inline constexpr u64 kMemMaxPages = u64{1} << 27; // 512 GiB: three levels
inline constexpr u32 kPageUnits = 64;             // pages a step (§2.1's kZeroStep, kUnmapStep)
inline constexpr u64 kSoftA = u64{1} << 60;       // a page's entry: used since SCAN cleared it
inline constexpr u64 kSoftD = u64{1} << 61;       // written since then
inline constexpr u64 kSoftBits = kSoftA | kSoftD;

constexpr u8 index_height(u64 max_pages)
{
	u8 h = 1;
	while (h < 3 && max_pages > u64{1} << (kFanoutBits * h)) {
		h++;
	}
	return h;
}

template <MemWorld W, class A> struct PageIndex {
	static constexpr u32 digit(u64 page, u8 level)
	{
		return u32(page >> (kFanoutBits * (level - 1U))) & (kFanout - 1);
	}

	static Pfn lookup(Pfn root, u8 height, u64 page)
	{
		Pfn n = root;
		for (u8 l = height; n != kNoPfn && l > 0; l--) {
			n = Pfn(W::node_load(n, digit(page, l)));
		}
		return n;
	}

	// The node that has `page`'s entry, or kNoPfn.
	static Pfn leaf(Pfn root, u8 height, u64 page)
	{
		Pfn n = root;
		for (u8 l = height; n != kNoPfn && l > 1; l--) {
			n = Pfn(W::node_load(n, digit(page, l)));
		}
		return n;
	}
	// A page's whole entry: its frame and its soft bits. 0: a hole.
	static u64 entry(Pfn root, u8 height, u64 page)
	{
		const Pfn n = leaf(root, height, page);
		return n != kNoPfn ? W::node_load(n, digit(page, 1)) : 0;
	}
	// Sets `bits` at a page that is there.
	static void mark(Pfn root, u8 height, u64 page, u64 bits)
	{
		const Pfn n = leaf(root, height, page);
		if (n == kNoPfn) {
			return;
		}
		const u64 e = W::node_load(n, digit(page, 1));
		if (Pfn(e) != kNoPfn && (e & bits) != bits) {
			W::node_store(n, digit(page, 1), e | bits);
		}
	}
	// The soft bits of the pages from `first` on, bit i of `accessed` and `dirty` for page
	// first + i, up to 64 of them; those in `clear` are taken away.
	static void soft(Pfn root, u8 height, u64 first, u32 pages, u64 clear, u64& accessed,
	                 u64& dirty)
	{
		accessed = dirty = 0;
		Pfn n = kNoPfn;
		for (u32 i = 0; i < pages; i++) {
			const u64 page = first + i;
			if (i == 0 || digit(page, 1) == 0) {
				n = leaf(root, height, page);
			}
			if (n == kNoPfn) {
				continue;
			}
			const u64 e = W::node_load(n, digit(page, 1));
			if (Pfn(e) == kNoPfn) {
				continue;
			}
			accessed |= u64{(e & kSoftA) != 0} << i;
			dirty |= u64{(e & kSoftD) != 0} << i;
			if ((e & clear) != 0) {
				W::node_store(n, digit(page, 1), e & ~clear);
			}
		}
	}
	// Takes the page at `page` out and gives it back, unless it has one of `keep`'s bits. 0: a
	// hole; 1: gone; 2: kept. Nodes stay: they are filled again, or go with the object.
	static u32 discard(Pfn root, u8 height, u64 page, u64 keep, A& frames)
	{
		const Pfn n = leaf(root, height, page);
		const u64 e = n != kNoPfn ? W::node_load(n, digit(page, 1)) : 0;
		if (Pfn(e) == kNoPfn) {
			return 0;
		}
		if ((e & keep) != 0) {
			return 2;
		}
		W::node_store(n, digit(page, 1), 0);
		frames.give(Pfn(e));
		return 1;
	}

	// Puts `p` in the hole at `page`. False: no frame for a node; the index is as it was, but for
	// empty nodes, which are filled or freed later.
	static bool insert(Pfn& root, u8 height, u64 page, Pfn p, A& frames)
	{
		if (root == kNoPfn) {
			root = frames.take(true);
		}
		if (root == kNoPfn) {
			return false;
		}
		Pfn n = root;
		for (u8 l = height; l > 1; l--) {
			const u32 i = digit(page, l);
			Pfn next = Pfn(W::node_load(n, i));
			if (next == kNoPfn) {
				next = frames.take(true);
				if (next == kNoPfn) {
					return false;
				}
				W::node_store(n, i, next);
			}
			n = next;
		}
		W::node_store(n, digit(page, 1), p);
		return true;
	}

	// One step of a cut: at most kPageUnits entries from `cursor` on, which starts at `floor`;
	// pages and the nodes that hold nothing below `floor` are given back. True: nothing is left
	// from `floor` on; at floor 0 the root is gone too. `pages` counts the pages.
	static bool drop_step(Pfn& root, u8 height, u64& cursor, A& frames, u64 floor, u64& pages)
	{
		const u64 end = u64{1} << (kFanoutBits * height);
		Pfn path[4]{};
		for (u32 units = 0; units < kPageUnits; units++) {
			if (root == kNoPfn || cursor >= end) {
				return true;
			}
			u8 l = height;
			path[l] = root;
			Pfn below = kNoPfn;
			while ((below = Pfn(W::node_load(path[l], digit(cursor, l)))) != kNoPfn && l > 1) {
				path[--l] = below;
			}
			if (below != kNoPfn) {
				W::node_store(path[l], digit(cursor, l), 0);
				frames.give(below);
				pages++; // a level above 1 stops at holes only
			}
			// On to the next entry of this node; out of a node at its last.
			const u64 span = u64{1} << (kFanoutBits * (l - 1U));
			const u64 at = cursor;
			cursor = (cursor | (span - 1)) + 1;
			while (digit(at, l) == kFanout - 1 &&
			       (at & ~((u64{1} << (kFanoutBits * l)) - 1)) >= floor) {
				frames.give(path[l]);
				if (l == height) {
					root = kNoPfn;
					break;
				}
				l++;
				W::node_store(path[l], digit(at, l), 0);
			}
		}
		return root == kNoPfn || cursor >= end;
	}
};

} // namespace kaos::mem
