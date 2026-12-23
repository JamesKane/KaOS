// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The frame table (LLD-02.4 §3.2, §4.1): a sparse array of 16-byte records in the frame-table
// window, one per RAM frame from the lowest. Only the window's pages that hold records for RAM
// are backed, so a hole costs nothing; ranges whose records share a page share its frame.
//
//   1. frame_table_map: back the window with zeroed frames from the boot allocator and ask the
//      caller to map them (the kernel: LLD-01.5's kernel mapping, PTE_KERN_RW).
//   2. frame_table_fill: every RAM record Reserved; the boot allocator's frames Allocated, pool
//      Kernel, one unit; the rest of the usable list freed into the zones.
// The boot allocator is closed after step 2 (the caller's step 5).
#pragma once

#include "kaos/memory/boot_alloc.hpp"
#include "kaos/memory/buddy.hpp"
#include "kaos/memory/frame.hpp"

#include <cstdint>

namespace kaos::mem {

inline constexpr u64 kRecordsPerPage = kPageSize / sizeof(Frame);

// The window's pages that hold records for RAM, as runs [lo, hi) of page indices from the
// window's base, sorted; at most one run per RAM range.
struct WindowRuns {
	PfnRange run[kMaxRam];
	u32 n;
	u64 pages() const
	{
		u64 s = 0;
		for (u32 i = 0; i < n; i++) {
			s += run[i].pages();
		}
		return s;
	}
};
constexpr WindowRuns window_runs(const RamMap& ram)
{
	WindowRuns w{};
	for (u32 i = 0; i < ram.count(); i++) {
		u64 lo = u64{ram[i].lo - ram.first()} / kRecordsPerPage;
		u64 hi = (u64{ram[i].hi - ram.first()} + kRecordsPerPage - 1) / kRecordsPerPage;
		if (w.n && lo <= w.run[w.n - 1].hi) { // shares (or touches) the last run's page
			if (hi > w.run[w.n - 1].hi) {
				w.run[w.n - 1].hi = Pfn(hi);
			}
		} else {
			w.run[w.n++] = {Pfn(lo), Pfn(hi)};
		}
	}
	return w;
}

// Step 1. `map(window_page, first_frame, pages)` maps `pages` window pages from `window_page` to
// frames from `first_frame`, and returns false if it cannot (no frames for page tables). Each
// run is taken in one piece if it fits, else page by page. False if frames run out.
template <FrameWorld W, class Map> bool frame_table_map(BootAlloc& ba, const RamMap& ram, Map&& map)
{
	const WindowRuns w = window_runs(ram);
	for (u32 i = 0; i < w.n; i++) {
		const u64 pages = w.run[i].pages();
		if (Pfn p = ba.alloc(pages); p != kNoPfn) {
			for (u64 j = 0; j < pages; j++) {
				W::zero_frame(Pfn(p + j));
			}
			if (!map(u64{w.run[i].lo}, p, pages)) {
				return false;
			}
			continue;
		}
		for (u64 j = 0; j < pages; j++) {
			Pfn p = ba.alloc(1);
			if (p == kNoPfn) {
				return false;
			}
			W::zero_frame(p);
			if (!map(u64{w.run[i].lo} + j, p, 1)) {
				return false;
			}
		}
	}
	return true;
}

// Where the contiguous pool goes (§4.4): `pages` frames, a multiple of 2 MiB, at the top of what
// boot has left of Low, or of General if there is no Low; a smaller machine gives an eighth of it
// at most. Empty: no room.
constexpr PfnRange contig_place(const RamMap& ram, const BootAlloc& ba, Pfn low_limit, u64 pages)
{
	constexpr Pfn kBlock = Pfn{1} << kBlockOrder;
	const bool low = low_limit != kNoPfn && low_limit > ram.first();
	const Pfn end = low && low_limit < ram.end() ? low_limit : ram.end();
	u64 usable = 0;
	for (u32 i = 0; i < ba.usable_count(); i++) {
		const PfnRange r = ba.usable(i);
		usable += r.lo < end ? (r.hi < end ? r.hi : end) - r.lo : 0;
	}
	pages = (pages < usable / 8 ? pages : usable / 8) & ~u64{kBlock - 1};
	for (u32 i = ba.usable_count(); pages != 0 && i-- > 0;) {
		const PfnRange r = ba.usable(i);
		Pfn hi = r.hi < end ? r.hi : end;
		for (u32 t = 0; t < ba.taken_count(); t++) { // boot takes from the top down
			hi = ba.taken(t).lo >= r.lo && ba.taken(t).lo < hi ? ba.taken(t).lo : hi;
		}
		hi &= ~(kBlock - 1);
		if (hi > r.lo && hi - r.lo >= pages) {
			return {Pfn(hi - pages), hi};
		}
	}
	return {};
}

// Step 2. `low_limit`: the Low zone's end (§4.4), kNoPfn for none; `contig`: contig_place's.
template <FrameWorld W>
void frame_table_fill(Node& n, const RamMap& ram, const BootAlloc& ba, Pfn low_limit,
                      PfnRange contig = {})
{
	node_init(n, ram, low_limit, contig);
	for (u32 i = 0; i < ram.count(); i++) {
		for (Pfn p = ram[i].lo; p < ram[i].hi; p++) {
			const u32 z = detail::zone_index(n, p);
			set_meta<W>(p, {kNoPfn, 0, FrameState::Reserved, pool_byte(Pool(z), kNotHead)});
			set_counts<W>(p, 0, 0);
		}
	}
	PfnRange taken[kMaxTaken];
	const u32 nt = ba.taken_count();
	for (u32 i = 0; i < nt; i++) {
		taken[i] = ba.taken(i);
		for (Pfn p = taken[i].lo; p < taken[i].hi; p++) {
			set_meta<W>(p, {kNoPfn, 0, FrameState::Allocated, pool_byte(Pool::Kernel, kNotHead)});
			set_counts<W>(p, 0, 1);
		}
	}
	detail::sort_ranges(taken, nt);
	for (u32 i = 0; i < ba.usable_count(); i++) { // the usable list minus what was taken
		Pfn cur = ba.usable(i).lo, hi = ba.usable(i).hi;
		for (u32 j = 0; j < nt && cur < hi; j++) {
			if (taken[j].hi <= cur || taken[j].lo >= hi) {
				continue;
			}
			if (taken[j].lo > cur) {
				free_range<W>(n, cur, taken[j].lo);
			}
			if (taken[j].hi > cur) {
				cur = taken[j].hi;
			}
		}
		if (cur < hi) {
			free_range<W>(n, cur, hi);
		}
	}
	n.frames_total = ba.usable_pages();
}

// Reserved frames [lo, hi) that boot is done with (the devicetree blob, the end of the boot
// image) join the zones; those it goes on using (the boot image's) become Allocated, one unit
// each, and are freed like any other frame. Both count in frames_total from then on.
template <FrameWorld W> void reserved_free(Node& n, Pfn lo, Pfn hi)
{
	W::fetch_add(&n.frames_total, u64{hi} - lo, Order::relaxed);
	free_range<W>(n, lo, hi);
}
template <FrameWorld W> void reserved_take(Node& n, Pfn lo, Pfn hi)
{
	W::fetch_add(&n.frames_total, u64{hi} - lo, Order::relaxed);
	for (Pfn p = lo; p < hi; p++) {
		detail::mark_allocated<W>(p, 1, detail::zone_index(n, p));
	}
}

} // namespace kaos::mem
