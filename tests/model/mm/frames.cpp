// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// mm.m7 (LLD-02.4 §8.2 M-7): one core flushes a magazine's batch, one frees a frame whose buddy is
// free, and one refills its magazine, on the kernel's own buddy lists. Afterwards every frame is
// in exactly one place, a list or a batch, and no block is a list's whose buddy is there too.
#include "../harness.hpp"
#include "kaos/check/checked_world.hpp"

#include <cstdint>
#include <cstdio>
#include <kaos/memory/buddy.hpp>

namespace {

namespace mem = kaos::mem;
namespace ck = kaos::check;
using ck::CheckedWorld;
using ck::Model;
using ck::Region;
using ck::Result;
using kaos::model::Case;
using mem::Pfn;
using mem::u32;
using mem::u64;
using mem::u8;

constexpr Pfn kFirst = 4;
constexpr u32 kFrames = 4;

struct Memory {
	mem::Frame record[kFrames];
	u64 word[kFrames][2];
};
Memory g_mem;
mem::Node g_node;
mem::RamMap g_ram;
mem::Batch g_flushed, g_refilled;

struct World : CheckedWorld {
	static u32 index(Pfn p)
	{
		ck::expect(p >= kFirst && p < kFirst + kFrames, "a frame that is not there");
		return (p - kFirst) % kFrames;
	}
	static mem::Frame* frame(Pfn p) { return &g_mem.record[index(p)]; }
	static u64 node_load(Pfn p, unsigned w)
	{
		return load(&g_mem.word[index(p)][w], mem::Order::relaxed);
	}
	static void node_store(Pfn p, unsigned w, u64 v)
	{
		store(&g_mem.word[index(p)][w], v, mem::Order::relaxed);
	}
	static void zero_frame(Pfn) {}
};
struct Unlocked : World {
	static constexpr mem::BuddyFlaws buddy_flaws{.refill_unlocked = true};
};
struct DropsLast : World {
	static constexpr mem::BuddyFlaws buddy_flaws{.flush_drops_last = true};
};

// 4 and 5 are in core 0's batch, 6 is allocated, 7 is on the list of order 0.
void reset()
{
	const mem::ByteRange ram[] = {{mem::pa_of(kFirst), kFrames * mem::kPageSize}};
	g_ram.init(ram, 1);
	mem::node_init(g_node, g_ram, mem::kNoPfn);
	g_mem = {};
	const auto set = [](Pfn p, mem::FrameState s, u8 order, u32 units) {
		mem::Frame& f = g_mem.record[p - kFirst];
		f.state = u8(s);
		f.pool = mem::pool_byte(mem::Pool::General, order);
		f.sharers = units;
	};
	set(4, mem::FrameState::Free, mem::kNotHead, 0);
	set(5, mem::FrameState::Free, mem::kNotHead, 0);
	set(6, mem::FrameState::Allocated, mem::kNotHead, 1);
	set(7, mem::FrameState::Free, 0, 0);
	mem::Zone& z = g_node.zone[u32(mem::Pool::General)];
	z.area.head[0] = 7;
	z.area.count[0] = 1;
	z.free_frames = 1;
	g_node.frames_total = kFrames;
	g_node.frames_free = 3;
	g_flushed = {.count = 2, .pfn = {4, 5}};
	g_refilled = {};
}

std::optional<std::string> final(std::span<const bool> done, std::span<const std::int64_t>)
{
	for (const bool d : done) {
		if (!d) {
			return "a thread never finished";
		}
	}
	u32 places[kFrames]{};
	u64 on_lists = 0;
	const mem::Zone& z = g_node.zone[u32(mem::Pool::General)];
	for (u8 k = 0; k <= 2; k++) {
		u64 n = 0;
		for (Pfn p = z.area.head[k]; p != mem::kNoPfn; n++) {
			if (p < kFirst || p + (1U << k) > kFirst + kFrames || n > kFrames) {
				return "a list leads nowhere";
			}
			for (Pfn i = p; i < p + (1U << k); i++) {
				places[i - kFirst]++;
			}
			on_lists += 1U << k;
			p = Pfn(ck::peek(&g_mem.word[p - kFirst][0]));
		}
		if (n != z.area.count[k]) {
			return "a list's count is wrong";
		}
		if (k < 2 && n > (kFrames >> (k + 1U))) {
			return "two buddies on one list";
		}
	}
	for (u32 i = 0; i < g_refilled.count; i++) {
		places[g_refilled.pfn[i] - kFirst]++;
	}
	for (const u32 n : places) {
		if (n != 1) {
			return n == 0 ? "a frame was lost" : "a frame is in two places";
		}
	}
	if (on_lists != z.free_frames) {
		return "free_frames is wrong";
	}
	if (ck::peek(&g_node.frames_free) != kFrames) {
		return "frames_free is wrong";
	}
	return std::nullopt;
}

template <class W> Result m7()
{
	Model m;
	m.name = "mm.m7";
	m.regions = {Region{std::as_writable_bytes(std::span(&g_mem, 1)), -1, false, "frames"},
	             Region{std::as_writable_bytes(std::span(&g_node.lock, 1)), -1, false, "lock"},
	             Region{std::as_writable_bytes(std::span(&g_node.frames_free, 1)), -1, false,
	                    "frames_free"}};
	m.reset = reset;
	m.threads = {[] { mem::flush<W>(g_node, g_flushed); }, [] { mem::free_block<W>(g_node, 6, 0); },
	             [] { (void)mem::refill<W>(g_node, g_refilled); }};
	m.final = final;
	return ck::check(m);
}

using E = Case::Expect;
// The case table: if it cannot be built, the run cannot start either.
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const Case kCases[] = {
    {"mm.m7", E::pass, m7<World>, nullptr, true},
    {"mm.m7.flaw.refill-unlocked", E::flaw, m7<Unlocked>, "a frame that is not there"},
    {"mm.m7.flaw.flush-drops-last", E::flaw, m7<DropsLast>, "a frame was lost"},
};

} // namespace

int main(int argc, char** argv)
{
	try {
		return kaos::model::run_cases(argc, argv, kCases);
	} catch (...) {
		std::fputs("frames: an exception ended the run\n", stderr);
		return 2;
	}
}
