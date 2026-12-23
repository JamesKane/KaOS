// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-02.4 §8.1 for M1.frames: the frame record, the RAM map, the boot allocator, the frame
// table, the buddy against an oracle bitmap, and the magazines across virtual and real cores.
// The fake world refuses any record or frame outside RAM, so a lookup in a hole fails the test.
//
// Controls (built with KAOS_FRAMES_FLAW): 1 merges across the zone boundary, which the oracle
// run must catch; 2 makes a magazine flush drop its last frame, which the recount must catch.
#include <array>
#include <cstdint>
#include <cstdio>
#include <kaos/ktest/ktest.hpp>
#include <kaos/memory/frame_table.hpp>
#include <kaos/sync/native_world.hpp>
#include <thread>
#include <vector>

#ifndef KAOS_FRAMES_FLAW
#define KAOS_FRAMES_FLAW 0
#endif

using namespace kaos::mem;

namespace {

// Shared state of the fake machine: records and the first two words of every frame.
struct Machine {
	const RamMap* ram = nullptr;
	Pfn first = 0;
	std::vector<Frame> records;
	std::vector<std::array<u64, 2>> words;
	std::vector<u8> zeroed;
	u64 outside = 0; // lookups outside RAM
};
Machine g_m;

struct FakeWorld : kaos::sync::NativeWorld {
	static constexpr BuddyFlaws buddy_flaws{.merge_across_zones = KAOS_FRAMES_FLAW == 1,
	                                        .flush_drops_last = KAOS_FRAMES_FLAW == 2};
	static std::size_t index(Pfn p)
	{
		if (!g_m.ram->contains(p)) {
			g_m.outside++;
			std::fprintf(stderr, "lookup of frame %#x outside RAM\n", p);
			std::abort();
		}
		return p - g_m.first;
	}
	static Frame* frame(Pfn p) { return &g_m.records[index(p)]; }
	// The kernel has no address for a frame of the attribute pool.
	static std::size_t reach(Pfn p)
	{
		if (meta<FakeWorld>(p).pool_of() == Pool::Attr) {
			std::fprintf(stderr, "a look into frame %#x of the attribute pool\n", p);
			std::abort();
		}
		return index(p);
	}
	static u64 node_load(Pfn p, unsigned w) { return g_m.words[reach(p)][w]; }
	static void node_store(Pfn p, unsigned w, u64 v) { g_m.words[reach(p)][w] = v; }
	static void zero_frame(Pfn p)
	{
		(void)reach(p);
		g_m.zeroed[index(p)] = 1;
		g_m.words[index(p)] = {0, 0};
	}
};
static_assert(FrameWorld<FakeWorld>);
using W = FakeWorld;

constexpr u64 MiB = u64{1} << 20, GiB = u64{1} << 30;

// RAM: 2 GiB from 2 GiB, a 1 GiB hole, then 512 MiB and an odd page and a half (the half is cut).
const ByteRange kRam[] = {{5 * GiB, 512 * MiB + 0x1800}, {2 * GiB, 2 * GiB}};
// Firmware, the image, the blob (unaligned), the initrd, the panic page.
const ByteRange kExcl[] = {{2 * GiB, u64{256} * 1024},
                           {2 * GiB + 2 * MiB, 3 * MiB},
                           {3 * GiB + 0x123, 0x2000},
                           {5 * GiB + 16 * MiB, 8 * MiB},
                           {4 * GiB - kPageSize, kPageSize}};
constexpr Pfn kLowLimit = pfn_of(2 * GiB) + 0x12345; // not aligned to anything large

RamMap g_ram;

// A fresh machine: RAM map, boot allocator after `boot_pages` single-frame allocations, the
// frame table mapped and filled.
struct Booted {
	BootAlloc ba{};
	Node node{};
	u64 window_pages = 0;
};
void boot(Booted& b, u32 boot_pages = 10, u64 contig_pages = 0)
{
	g_ram.init(kRam, 2);
	g_m.ram = &g_ram;
	g_m.first = g_ram.first();
	const std::size_t span = g_ram.end() - g_ram.first();
	g_m.records.assign(span, Frame{});
	g_m.words.assign(span, {0, 0});
	g_m.zeroed.assign(span, 0);
	b.ba.init(g_ram, kExcl, 5);
	for (u32 i = 0; i < boot_pages; i++) {
		b.ba.alloc(1);
	}
	frame_table_map<W>(b.ba, g_ram, [&](u64, Pfn, u64 pages) {
		b.window_pages += pages;
		return true;
	});
	frame_table_fill<W>(b.node, g_ram, b.ba, kLowLimit,
	                    contig_place(g_ram, b.ba, kLowLimit, contig_pages));
	b.ba.close();
}

struct Shape {
	u64 count[kZones][kMaxOrder + 1];
	bool operator==(const Shape&) const = default;
};
Shape shape(const Node& n)
{
	Shape s{};
	for (u32 z = 0; z < kZones; z++) {
		for (u32 k = 0; k <= kMaxOrder; k++) {
			s.count[z][k] = n.zone[z].area.count[k];
		}
	}
	return s;
}

u64 frames_free(Node& n)
{
	return W::load(&n.frames_free, Order::relaxed);
}

struct Rng {
	u64 s;
	u64 next()
	{
		s ^= s << 13;
		s ^= s >> 7;
		s ^= s << 17;
		return s;
	}
	u64 below(u64 n) { return next() % n; }
};

} // namespace

KTEST_CASE(frames, record_layout)
{
	CHECK(sizeof(Frame) == 16);
	Meta m{0x12345678, 0xBEEF, FrameState::Draining, pool_byte(Pool::Low, 7)};
	Meta u = Meta::unpack(m.pack());
	CHECK(u.link == 0x12345678 && u.dma_loans == 0xBEEF && u.state == FrameState::Draining);
	CHECK(u.pool_of() == Pool::Low && u.order() == 7);
	CHECK(pool_byte(Pool::Kernel, kNotHead) == 0x9F);
	CHECK(counts_word(3, 1) == (u64{1} << 32 | 3));
}

KTEST_CASE(frames, ram_map)
{
	RamMap r;
	REQUIRE(r.init(kRam, 2));
	CHECK(r.count() == 2);
	CHECK(r.first() == pfn_of(2 * GiB));               // sorted
	CHECK(r.end() == pfn_of(5 * GiB + 512 * MiB) + 1); // the odd half page cut
	CHECK(r.contains(pfn_of(2 * GiB)) && r.contains(pfn_of(4 * GiB) - 1));
	CHECK(!r.contains(pfn_of(4 * GiB)) && !r.contains(pfn_of(5 * GiB) - 1));
	CHECK(r.contains(pfn_of(5 * GiB)) && !r.contains(r.end()) && !r.contains(0));
	const ByteRange overlap[] = {{2 * GiB, 2 * GiB}, {3 * GiB, GiB}};
	CHECK(!r.init(overlap, 2));
	const ByteRange beyond[] = {{u64{1} << 44, GiB}};
	CHECK(!r.init(beyond, 1));
	const ByteRange low[] = {{0, 2 * MiB}}; // frame 0 is never RAM
	REQUIRE(r.init(low, 1));
	CHECK(r.first() == 1 && !r.contains(0));
}

KTEST_CASE(frames, boot_alloc)
{
	RamMap r;
	REQUIRE(r.init(kRam, 2));
	BootAlloc ba;
	REQUIRE(ba.init(r, kExcl, 5) == BootAlloc::Init::Ok);
	// Exclusions aligned outward, RAM inward: the blob's two pages and a byte become three.
	const PfnRange want[] = {
	    {pfn_of(2 * GiB + u64{256} * 1024), pfn_of(2 * GiB + 2 * MiB)},
	    {pfn_of(2 * GiB + 5 * MiB), pfn_of(3 * GiB)},
	    {pfn_of(3 * GiB) + 3, pfn_of(4 * GiB) - 1},
	    {pfn_of(5 * GiB), pfn_of(5 * GiB + 16 * MiB)},
	    {pfn_of(5 * GiB + 24 * MiB), pfn_of(5 * GiB + 512 * MiB) + 1},
	};
	REQUIRE(ba.usable_count() == 5);
	for (u32 i = 0; i < 5; i++) {
		CHECK(ba.usable(i).lo == want[i].lo && ba.usable(i).hi == want[i].hi);
	}

	// From the top of the highest range, each allocation below the last, recorded as one run.
	const Pfn top = want[4].hi;
	CHECK(ba.alloc(1) == top - 1);
	CHECK(ba.alloc(4) == top - 5);
	CHECK(ba.taken_count() == 1 && ba.taken(0).lo == top - 5 && ba.taken(0).hi == top);
	// Alignment: the skipped frames are not taken.
	const Pfn a = ba.alloc(512, 512);
	CHECK(a % 512 == 0 && a + 512 <= top - 5);
	CHECK(ba.taken_count() == 2 && !ba.is_taken(top - 6) && ba.is_taken(a));
	// Too big for the top range: the next one down.
	const Pfn big = ba.alloc(want[4].pages());
	CHECK(big >= want[2].lo && big < want[2].hi);
	CHECK(ba.alloc(u64{1} << 30) == kNoPfn);
	CHECK(ba.alloc(1, 3) == kNoPfn); // not a power of two
	ba.close();
	CHECK(ba.alloc(1) == kNoPfn);

	ByteRange all[] = {{0, u64{1} << 44}};
	CHECK(ba.init(r, all, 1) == BootAlloc::Init::NoUsable);
	ByteRange many[kMaxExcluded + 1]{};
	CHECK(ba.init(r, many, kMaxExcluded + 1) == BootAlloc::Init::TooManyExcluded);
}

KTEST_CASE(frames, window_runs)
{
	// Records of frames 0..255 fill one page; ranges whose records share a page share it.
	const ByteRange near[] = {{2 * GiB, 100 * kPageSize},
	                          {2 * GiB + 200 * kPageSize, 100 * kPageSize}};
	RamMap r;
	REQUIRE(r.init(near, 2));
	WindowRuns w = window_runs(r);
	CHECK(w.n == 1 && w.run[0].lo == 0 && w.run[0].hi == 2);
	REQUIRE(r.init(kRam, 2));
	w = window_runs(r);
	CHECK(w.n == 2);
	CHECK(w.run[0].lo == 0 && w.run[0].hi == 2 * GiB / kPageSize / kRecordsPerPage);
	CHECK(w.run[1].lo == 3 * GiB / kPageSize / kRecordsPerPage);
	CHECK(w.run[1].hi ==
	      w.run[1].lo + (512 * MiB / kPageSize + 1 + kRecordsPerPage - 1) / kRecordsPerPage);
}

KTEST_CASE(frames, table)
{
	Booted b;
	boot(b);
	// The window: 2 GiB / 4 KiB × 16 B = 8 MiB, and 512 MiB + 1 page → 2 MiB + 1 page.
	CHECK(b.window_pages == 2048 + 513);
	CHECK(b.ba.taken_pages() == 10 + b.window_pages);
	u64 zeroed = 0;
	for (u8 z : g_m.zeroed) {
		zeroed += z;
	}
	CHECK(zeroed == b.window_pages);

	u64 reserved = 0, kernel = 0, free_ = 0;
	for (u32 i = 0; i < g_ram.count(); i++) {
		for (Pfn p = g_ram[i].lo; p < g_ram[i].hi; p++) {
			const Meta m = meta<W>(p);
			if (m.state == FrameState::Reserved) {
				reserved++;
			}
			if (m.state == FrameState::Allocated) {
				kernel++;
				CHECK(m.pool_of() == Pool::Kernel && sharers<W>(p) == 1);
			}
			if (m.state == FrameState::Free) {
				free_++;
				CHECK(u32(m.pool_of()) == (p < kLowLimit ? u32(Pool::Low) : u32(Pool::General)));
			}
		}
	}
	CHECK(kernel == b.ba.taken_pages());
	CHECK(free_ + kernel == b.ba.usable_pages());
	CHECK(reserved + free_ + kernel == u64{g_ram[0].pages()} + g_ram[1].pages());
	CHECK(meta<W>(pfn_of(2 * GiB)).state == FrameState::Reserved);     // firmware
	CHECK(meta<W>(pfn_of(3 * GiB) + 2).state == FrameState::Reserved); // the blob, outward
	CHECK(b.node.frames_total == b.ba.usable_pages());
	CHECK(frames_free(b.node) == free_);
	const Audit a = audit<W>(b.node);
	CHECK_MSG(!a.fault, a.fault);
	CHECK(a.list_frames == free_);
	// A 2 GiB range from 2 GiB holds order-18 blocks above the Low zone: 3 GiB to 4 GiB less
	// the blob and the panic page cannot be one, 2.25 GiB to 2.5 GiB can... the largest present:
	CHECK(b.node.zone[u32(Pool::General)].area.count[kMaxOrder] == 0);
	CHECK(b.node.zone[u32(Pool::General)].area.count[kMaxOrder - 1] >= 1);
	CHECK(b.node.zone[u32(Pool::Low)].free_frames > 0);
	CHECK(b.node.zone[u32(Pool::Contig)].free_frames == 0);
}

// Boot's own frames afterwards: the blob's freed, the firmware's used and then dropped.
KTEST_CASE(frames, reserved)
{
	Booted b;
	boot(b);
	const u64 total = b.node.frames_total, before = frames_free(b.node);
	const Pfn blob = pfn_of(3 * GiB) + 2, image = pfn_of(2 * GiB);
	REQUIRE(meta<W>(blob).state == FrameState::Reserved &&
	        meta<W>(image + 7).state == FrameState::Reserved);
	reserved_free<W>(b.node, blob, blob + 1);
	CHECK(meta<W>(blob).state == FrameState::Free);
	reserved_take<W>(b.node, image, image + 8);
	CHECK(b.node.frames_total == total + 9 && frames_free(b.node) == before + 1);
	for (Pfn p = image; p < image + 8; p++) {
		CHECK(meta<W>(p).state == FrameState::Allocated && sharers<W>(p) == 1);
		free_block<W>(b.node, p, 0);
	}
	CHECK(frames_free(b.node) == before + 9);
	const Audit a = audit<W>(b.node);
	CHECK_MSG(!a.fault, a.fault);
	CHECK(a.list_frames == before + 9);
}

KTEST_CASE(frames, buddy_oracle)
{
	Booted b;
	boot(b);
	const Shape initial = shape(b.node);
	const u64 initial_free = frames_free(b.node);
	std::vector<u8> used(g_m.records.size(), 0);
	struct Block {
		Pfn p;
		u8 k;
	};
	std::vector<Block> live;
	Rng rng{0x9E3779B97F4A7C15};
	u64 out = 0;
	bool mixed = false;
	for (int op = 0; op < 20000; op++) {
		if (live.empty() || rng.below(100) < 55) {
			const u8 k = u8(rng.below(rng.below(8) == 0 ? kMaxOrder + 1 : 6));
			const ZonePref pref = rng.below(4) == 0 ? ZonePref::Low : ZonePref::General;
			const Pfn p = alloc_block<W>(b.node, k, pref);
			if (p == kNoPfn) {
				continue;
			}
			const u64 n = u64{1} << k;
			CHECK(p % n == 0);
			const bool low = p < kLowLimit;
			for (u64 i = 0; i < n; i++) {
				if (used[p + i - g_m.first]) {
					CHECK_MSG(false, "a frame handed out twice");
					return;
				}
				used[p + i - g_m.first] = 1;
				if ((p + i < kLowLimit) != low) {
					mixed = true;
				}
			}
			if (pref == ZonePref::Low) {
				CHECK(p + n <= kLowLimit);
			}
			live.push_back({p, k});
			out += n;
		} else {
			const std::size_t i = rng.below(live.size());
			const Block bl = live[i];
			live[i] = live.back();
			live.pop_back();
			for (u64 j = 0; j < (u64{1} << bl.k); j++) {
				used[bl.p + j - g_m.first] = 0;
			}
			free_block<W>(b.node, bl.p, bl.k);
			out -= u64{1} << bl.k;
		}
		if (op % 2000 == 0) {
			const Audit a = audit<W>(b.node);
			CHECK_MSG(!a.fault, a.fault);
			if (a.fault) {
				return;
			}
		}
		CHECK(frames_free(b.node) + out == initial_free);
	}
	CHECK_MSG(!mixed, "zones mixed: a block spans the Low/General boundary");
	for (const Block& bl : live) {
		free_block<W>(b.node, bl.p, bl.k);
	}
	const Audit a = audit<W>(b.node);
	CHECK_MSG(!a.fault, a.fault);
	CHECK(frames_free(b.node) == initial_free);
	CHECK_MSG(shape(b.node) == initial, "freeing everything did not restore the initial blocks");
}

// §4.4, §4.6: runs and pages for devices of three reaches, and blocks that leave the direct map and
// come back, against an oracle: every frame is where its reach says, no run crosses a zone, and in
// the end every zone has what it had.
KTEST_CASE(frames, reach_and_attributes)
{
	Booted b;
	boot(b, 10, 16 * MiB / kPageSize);
	const Zone& pool = b.node.zone[u32(Pool::Contig)];
	REQUIRE(pool.hi - pool.lo == 16 * MiB / kPageSize && pool.hi <= kLowLimit);
	CHECK(pool.lo % 512 == 0 && pool.free_frames == pool.hi - pool.lo);
	const Shape initial = shape(b.node);
	const u64 initial_free = frames_free(b.node);
	Within low{}, high{}, both{};
	low.add(0, pa_of(kLowLimit) - 1);
	high.add(4 * GiB, 6 * GiB - 1);
	both.add(0, 4 * GiB - 1);
	both.add(5 * GiB, 6 * GiB - 1);
	const Within reaches[] = {Within{}, low, both, high};
	struct Block {
		Pfn p;
		u8 k;
	};
	std::vector<Block> live;
	std::vector<u8> used(g_m.records.size(), 0);
	Rng rng{0xC0FFEE};
	u64 converted = 0, restored = 0, from_pool = 0;
	const auto shrink = [&] {
		const Pfn p = alloc_attr<W>(b.node, kBlockOrder, {});
		if (p != kNoPfn) {
			retag_block<W>(b.node, p, false);
			free_block<W>(b.node, p, kBlockOrder);
			restored++;
		}
		return p != kNoPfn;
	};
	for (int op = 0; op < 20000; op++) {
		if (rng.below(200) == 0) {
			(void)shrink();
		} else if (live.empty() || rng.below(100) < 55) {
			const Within& w = reaches[rng.below(4)];
			const u8 k = u8(rng.below(kBlockOrder + 1));
			const bool attr = rng.below(2) == 0;
			Pfn p = attr ? alloc_attr<W>(b.node, k, w) : alloc_within<W>(b.node, k, w, k != 0);
			if (attr && p == kNoPfn) {
				p = alloc_within<W>(b.node, kBlockOrder, w, false);
				if (p != kNoPfn) {
					retag_block<W>(b.node, p, true);
					free_run<W>(b.node, p + (Pfn{1} << k), 512 - (u64{1} << k));
					converted++;
				}
			}
			if (&w == &reaches[3]) { // no zone is wholly in it, but a block may be
				CHECK(attr || p == kNoPfn);
			}
			if (p == kNoPfn) {
				continue;
			}
			CHECK(p % (Pfn{1} << k) == 0 && w.holds(p, p + (u64{1} << k)));
			from_pool += meta<W>(p).pool_of() == Pool::Contig ? 1 : 0;
			const u8 tag = meta<W>(p).pool;
			for (Pfn i = p; i < p + (Pfn{1} << k); i++) {
				if (used[i - g_m.first] != 0 || sharers<W>(i) != 1 || meta<W>(i).pool != tag ||
				    (meta<W>(i).pool_of() == Pool::Attr) != attr) {
					CHECK_MSG(false, "a frame handed out twice, or of another zone");
					return;
				}
				used[i - g_m.first] = 1;
			}
			live.push_back({p, k});
		} else {
			const std::size_t i = rng.below(live.size());
			const Block bl = live[i];
			live[i] = live.back();
			live.pop_back();
			std::fill_n(used.begin() + (bl.p - g_m.first), std::size_t{1} << bl.k, 0);
			free_run<W>(b.node, bl.p, u64{1} << bl.k);
		}
		if (op % 1000 == 0) {
			const Audit a = audit<W>(b.node);
			REQUIRE(!a.fault);
			CHECK(a.list_frames == frames_free(b.node));
		}
	}
	CHECK(converted > 20 && restored > 5 && from_pool > 100);
	for (const Block& bl : live) {
		free_block<W>(b.node, bl.p, bl.k);
	}
	while (shrink()) {
	}
	const Audit a = audit<W>(b.node);
	CHECK_MSG(!a.fault, a.fault);
	CHECK(b.node.zone[u32(Pool::Attr)].free_frames == 0);
	CHECK(frames_free(b.node) == initial_free);
	CHECK_MSG(shape(b.node) == initial, "a zone does not have what it had");
	// A run longer than the pool is of Low; a machine with little RAM gives little of it.
	const Pfn big = alloc_within<W>(b.node, 13, low, true);
	CHECK(big != kNoPfn && meta<W>(big).pool_of() == Pool::Low);
	CHECK(alloc_within<W>(b.node, kMaxOrder + 1, {}, true) == kNoPfn);
	const PfnRange most = contig_place(g_ram, b.ba, kNoPfn, ~u64{0});
	CHECK(most.pages() <= b.ba.usable_pages() / 8 && most.pages() % 512 == 0 && most.pages() != 0);
	CHECK(contig_place(g_ram, b.ba, kNoPfn, 0).pages() == 0);
}

KTEST_CASE(frames, alloc_zero_and_exhaustion)
{
	Booted b;
	boot(b);
	Pfn p = alloc_block<W>(b.node, 3, ZonePref::General, true);
	REQUIRE(p != kNoPfn);
	for (Pfn i = 0; i < 8; i++) {
		CHECK(g_m.zeroed[p + i - g_m.first] == 1);
	}
	// Drain Low, then it refuses; General is untouched by Low requests.
	const u64 general_before = b.node.zone[u32(Pool::General)].free_frames;
	const u64 low_before = b.node.zone[u32(Pool::Low)].free_frames;
	// Low is the RAM below the limit less the firmware (64 frames) and the image (768).
	CHECK(low_before == b.node.zone[u32(Pool::Low)].hi - b.node.zone[u32(Pool::Low)].lo - 64 - 768);
	u64 n = 0;
	while (alloc_block<W>(b.node, 0, ZonePref::Low) != kNoPfn) {
		n++;
	}
	CHECK(n == low_before);
	CHECK(b.node.zone[u32(Pool::General)].free_frames == general_before);
	CHECK(alloc_block<W>(b.node, kMaxOrder + 1) == kNoPfn);
}

KTEST_CASE(frames, magazines)
{
	Booted b;
	boot(b);
	const Shape initial = shape(b.node);
	const u64 initial_free = frames_free(b.node);
	Magazine mags[4]{};
	std::vector<std::vector<Pfn>> held(4);
	Rng rng{12345};
	u64 out = 0;
	for (int op = 0; op < 50000; op++) {
		const u32 c = u32(rng.below(4));
		if (held[c].empty() || rng.below(100) < 50) {
			const Pfn p = alloc0<W>(b.node, mags[c]);
			REQUIRE(p != kNoPfn);
			CHECK(meta<W>(p).state == FrameState::Allocated && sharers<W>(p) == 1);
			held[c].push_back(p);
			out++;
		} else { // free on any core: frames migrate between magazines
			const u32 from = u32(rng.below(4));
			if (held[from].empty()) {
				continue;
			}
			const std::size_t i = rng.below(held[from].size());
			const Pfn p = held[from][i];
			held[from][i] = held[from].back();
			held[from].pop_back();
			free0<W>(b.node, mags[c], p);
			out--;
		}
		CHECK(frames_free(b.node) + out == initial_free);
	}
	for (u32 c = 0; c < 4; c++) {
		for (Pfn p : held[c]) {
			free0<W>(b.node, mags[c], p);
		}
	}
	for (u32 c = 0; c < 4; c++) {
		for (Batch& bt : mags[c].b) {
			flush<W>(b.node, bt);
		}
	}
	const Audit a = audit<W>(b.node);
	CHECK_MSG(!a.fault, a.fault);
	CHECK_MSG(a.list_frames == frames_free(b.node),
	          "the recount disagrees with frames_free: a frame was lost");
	CHECK(shape(b.node) == initial);
}

KTEST_CASE(frames, magazines_threads)
{
	Booted b;
	boot(b);
	const Shape initial = shape(b.node);
	const u64 initial_free = frames_free(b.node);
	std::vector<std::thread> ts;
	ts.reserve(4);
	for (u32 c = 0; c < 4; c++) {
		ts.emplace_back([&b, c] {
			Magazine m{};
			std::vector<Pfn> held;
			Rng rng{0x1000 + c};
			for (int op = 0; op < 20000; op++) {
				if (held.empty() || rng.below(100) < 52) {
					const Pfn p = alloc0<W>(b.node, m);
					if (p != kNoPfn) {
						held.push_back(p);
					}
				} else {
					free0<W>(b.node, m, held.back());
					held.pop_back();
				}
			}
			for (Pfn p : held) {
				free0<W>(b.node, m, p);
			}
			for (Batch& bt : m.b) {
				flush<W>(b.node, bt);
			}
		});
	}
	for (auto& t : ts) {
		t.join();
	}
	const Audit a = audit<W>(b.node);
	CHECK_MSG(!a.fault, a.fault);
	CHECK(frames_free(b.node) == initial_free);
	CHECK(a.list_frames == initial_free);
	CHECK(shape(b.node) == initial);
}
