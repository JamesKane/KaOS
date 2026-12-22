// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Holding units (LLD-02.4 §4.2). `sharers` alone decides when a frame is free: an object or an
// index node that holds the frame is one unit, all its page-table entries together (`map_refs`)
// are one, all its loans to devices (`dma_loans`, §4.16) are one. The frame is free at the one
// decrement that takes `sharers` to zero.
//
// Why it is safe: `map_refs` or `dma_loans` goes 0 -> 1 only under the lock of an object that holds
// the frame, so a unit is present while another is added. It goes 1 -> 0 anywhere, and only gives
// back what it added.
#pragma once

#include "kaos/memory/frame.hpp"

namespace kaos::mem {

// §5.1: what the objects and mappings need of frames. alloc() gives a frame with one unit, or
// kNoPfn; free() takes back one whose units are gone.
template <class W>
concept MemWorld =
    FrameWorld<W> && sync::World32<W> && sync::BitWorld<W> && requires(Pfn p, bool zero) {
	    { W::alloc(zero) } -> std::same_as<Pfn>;
	    { W::free(p) } -> std::same_as<void>;
    };

// A count is refused before it can wrap, with room for the adds other cores have made and not yet
// undone. A world may narrow it for a test.
template <class W> u32 count_limit()
{
	if constexpr (requires {
		              { W::count_limit() } -> std::same_as<u32>;
	              }) {
		return W::count_limit();
	} else {
		return ~u32{0} - count_headroom(512);
	}
}

// The deliberate breaks of the controls and the models (§8), all false in the kernel. A test's
// build sets one by its macro, a model by its world.
struct UnitFlaws {
	bool no_undo = false;     // a refused add stays
	bool loan_unheld = false; // the loans are no unit
};
template <class W> consteval UnitFlaws unit_flaws_of()
{
	if constexpr (requires { W::unit_flaws; }) {
		return W::unit_flaws;
	} else {
#ifdef KAOS_MEM_FLAW_NO_UNDO
		return {.no_undo = true};
#elifdef KAOS_MEM_FLAW_LOAN_UNHELD
		return {.loan_unheld = true};
#else
		return {};
#endif
	}
}

namespace detail {
template <class W> bool count_up(u32* count, u32& old)
{
	old = W::fetch_add32(count, 1, Order::relaxed);
	if (old < count_limit<W>()) {
		return true;
	}
	if (!unit_flaws_of<W>().no_undo) {
		(void)W::fetch_add32(count, ~u32{0}, Order::relaxed);
	}
	return false;
}
} // namespace detail

// One more unit, for a caller that already reaches the frame through one. False: at the limit.
template <MemWorld W> bool hold(Pfn p)
{
	u32 old = 0;
	return detail::count_up<W>(&W::frame(p)->sharers, old);
}
// The one decrement. acq_rel: the last one sees every holder's writes before the frame is reused.
template <MemWorld W> void drop(Pfn p)
{
	if (W::fetch_add32(&W::frame(p)->sharers, ~u32{0}, Order::acq_rel) == 1) {
		KAOS_WORLD_ASSERT(W, W::load32(&W::frame(p)->map_refs, Order::relaxed) == 0);
		KAOS_WORLD_ASSERT(W, unit_flaws_of<W>().loan_unheld || meta<W>(p).dma_loans == 0);
		W::free(p);
	}
}
// A page-table entry for `p`, under the lock of an object that holds it. False: at the limit.
template <MemWorld W> bool map_ref(Pfn p)
{
	u32 old = 0;
	if (!detail::count_up<W>(&W::frame(p)->map_refs, old)) {
		return false;
	}
	if (old == 0 && !hold<W>(p)) {
		(void)W::fetch_add32(&W::frame(p)->map_refs, ~u32{0}, Order::relaxed);
		return false;
	}
	return true;
}
// The entry is gone, and no TLB holds it any more.
template <MemWorld W> void map_unref(Pfn p)
{
	if (W::fetch_add32(&W::frame(p)->map_refs, ~u32{0}, Order::acq_rel) == 1) {
		drop<W>(p);
	}
}

// One more attachment has the frame, under the lock of an object that holds it. False: at the
// limit. The count is a part of the frame's second word.
inline constexpr u64 kOneLoan = u64{1} << 32;
inline constexpr u32 kLoansMax = 0xFFFF - count_headroom(512);
template <MemWorld W> bool loan(Pfn p)
{
	u32* const word = &W::frame(p)->link;
	const u32 limit = count_limit<W>() < kLoansMax ? count_limit<W>() : kLoansMax;
	const u32 old = Meta::unpack(W::fetch_add(word, kOneLoan, Order::relaxed)).dma_loans;
	if (old >= limit || (old == 0 && !unit_flaws_of<W>().loan_unheld && !hold<W>(p))) {
		(void)W::fetch_add(word, u64{0} - kOneLoan, Order::relaxed);
		return false;
	}
	return true;
}
// It has it no more, and its device writes there no more.
template <MemWorld W> void unloan(Pfn p)
{
	const u64 old = W::fetch_add(&W::frame(p)->link, u64{0} - kOneLoan, Order::acq_rel);
	if (Meta::unpack(old).dma_loans == 1 && !unit_flaws_of<W>().loan_unheld) {
		drop<W>(p);
	}
}
// An object lets the frame go. One that is on loan is Draining from then on: in no index, so
// nothing more can reach it, and freed when its last loan ends. The state is for reports.
template <MemWorld W> void drop_page(Pfn p)
{
	for (u64 w = W::load(&W::frame(p)->link, Order::relaxed); Meta::unpack(w).dma_loans != 0;
	     w = W::load(&W::frame(p)->link, Order::relaxed)) {
		Meta m = Meta::unpack(w);
		m.state = FrameState::Draining;
		if (W::cas(&W::frame(p)->link, w, m.pack(), Order::relaxed)) {
			break;
		}
	}
	drop<W>(p);
}

} // namespace kaos::mem
