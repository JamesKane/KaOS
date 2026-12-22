// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The page index of a Memory (LLD-02.4 §3.4): a radix tree whose nodes are frames of 512 entries.
// Level 1 holds page frames, level L nodes of level L - 1; the root is at `height`. An entry is a
// frame number, 0 a hole. All under the object's lock, but for drop_step, which is alone.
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
