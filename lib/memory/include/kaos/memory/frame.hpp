// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Frame numbers, the 16-byte frame record and its states (LLD-02.4 §2, §3.1), and the frame
// world: what the allocator may do to frames (§5.1). The record's two 64-bit words go through
// the world, so the checker sees every access: word 0 holds the counts, word 1 the link and the
// allocator's bytes, which are touched only under the lock that owns the frame at that moment.
#pragma once

#include "kaos/sync/world.hpp"

#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>

namespace kaos::mem {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using sync::Order;

// ---- §2.1 ----------------------------------------------------------------------------------
inline constexpr unsigned kPageShift = 12;
inline constexpr u64 kPageSize = u64{1} << kPageShift;
inline constexpr u8 kMaxOrder = 18;  // 1 GiB blocks
inline constexpr u8 kBlockOrder = 9; // 2 MiB
inline constexpr u32 kMagBatch = 32;
inline constexpr u32 kMagBatches = 2;
constexpr u32 count_headroom(u32 cores)
{
	return 2 * cores + 1;
}

// ---- §2.2 ----------------------------------------------------------------------------------
using Pfn = u32;
inline constexpr Pfn kNoPfn = 0;
constexpr Pfn pfn_of(u64 pa)
{
	return Pfn(pa >> kPageShift);
}
constexpr u64 pa_of(Pfn p)
{
	return u64{p} << kPageShift;
}

// Where a device can reach (§4.4): frames inside either window, [lo, hi). No window: anywhere.
struct Within {
	Pfn lo[2], hi[2];
	u32 n;
	constexpr bool holds(u64 from, u64 to) const
	{
		return n == 0 || (from >= lo[0] && to <= hi[0]) || (n > 1 && from >= lo[1] && to <= hi[1]);
	}
	// Bytes [first, last]: the whole frames among them.
	constexpr void add(u64 first, u64 last)
	{
		constexpr u64 most = ~Pfn{0};
		const u64 from = first / kPageSize + (first % kPageSize != 0 ? 1 : 0);
		const u64 to = last / kPageSize + (last % kPageSize == kPageSize - 1 ? 1 : 0);
		lo[n] = Pfn(from < most ? from : most);
		hi[n] = Pfn(to < most ? to : most);
		n++;
	}
};

// ---- §2.3 ----------------------------------------------------------------------------------
enum class FrameState : u8 {
	Free = 0,
	Allocated = 1,
	Draining = 2,
	Reserved = 3,
	Bad = 4,
	Quarantined = 5
};
enum class Pool : u8 { General = 0, Low = 1, Contig = 2, Attr = 3, Kernel = 4 };
// The pool byte's order bits hold a free block's order on its HEAD frame while the block is on
// a buddy list, and kNotHead on every other frame (interior frames, frames in a magazine,
// allocated frames). So "Free with order k" is true of a list head and of nothing else.
inline constexpr u8 kNotHead = 31;
constexpr u8 pool_byte(Pool p, u8 order)
{
	return u8((unsigned(p) << 5) | unsigned(order));
}

// ---- §3.1 ----------------------------------------------------------------------------------
struct alignas(8) Frame { // 16 bytes, Ath-04 §2 and Athanor lib/memory/Frame.swift
	u32 map_refs;         // +0   page-table entries naming the frame
	u32 sharers;          // +4   holding units (§4.2)
	u32 link;      // +8   free: the next block's Pfn (a copy of the list link, for debuggers)
	u16 dma_loans; // +12  attachments to streams
	u8 state;      // +14  FrameState
	u8 pool;       // +15  bits 0-4 order or kNotHead, bits 5-7 Pool
};
static_assert(sizeof(Frame) == 16 && alignof(Frame) == 8);
static_assert(offsetof(Frame, map_refs) == 0 && offsetof(Frame, sharers) == 4 &&
              offsetof(Frame, link) == 8 && offsetof(Frame, dma_loans) == 12 &&
              offsetof(Frame, state) == 14 && offsetof(Frame, pool) == 15);
static_assert(std::endian::native == std::endian::little, "the word packing below assumes it");

// Word 1, unpacked.
struct Meta {
	Pfn link;
	u16 dma_loans;
	FrameState state;
	u8 pool;
	constexpr Pool pool_of() const { return Pool(pool >> 5); }
	constexpr u8 order() const { return pool & 31; }
	constexpr u64 pack() const
	{
		return u64{link} | u64{dma_loans} << 32 | u64(state) << 48 | u64{pool} << 56;
	}
	static constexpr Meta unpack(u64 w)
	{
		return {Pfn(w), u16(w >> 32), FrameState(u8(w >> 48)), u8(w >> 56)};
	}
};
// Word 0: sharers in the high half.
constexpr u64 counts_word(u32 map_refs, u32 sharers)
{
	return u64{map_refs} | u64{sharers} << 32;
}

// ---- §5.1: the frame world -------------------------------------------------------------------
// A sync::World that can also find a frame's record, read and write the first words of a frame
// itself (the buddy's list links, kept in a free block's head frame through the direct map), and
// zero a frame. The kernel's world reaches frames through the direct map, a host test's through
// arrays, the checker's through its own memory.
template <class W>
concept FrameWorld = sync::World<W> && requires(Pfn p, unsigned word, u64 v) {
	{ W::frame(p) } -> std::same_as<Frame*>;
	{ W::node_load(p, word) } -> std::same_as<u64>;
	{ W::node_store(p, word, v) } -> std::same_as<void>;
	{ W::zero_frame(p) } -> std::same_as<void>;
};

template <FrameWorld W> Meta meta(Pfn p)
{
	return Meta::unpack(W::load(&W::frame(p)->link, Order::relaxed));
}
template <FrameWorld W> void set_meta(Pfn p, Meta m)
{
	W::store(&W::frame(p)->link, m.pack(), Order::relaxed);
}
template <FrameWorld W> void set_counts(Pfn p, u32 map_refs, u32 sharers)
{
	W::store(&W::frame(p)->map_refs, counts_word(map_refs, sharers), Order::relaxed);
}
template <FrameWorld W> u32 sharers(Pfn p)
{
	return u32(W::load(&W::frame(p)->map_refs, Order::relaxed) >> 32);
}

} // namespace kaos::mem
