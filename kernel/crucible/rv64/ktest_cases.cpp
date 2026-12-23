// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The debug kernel's ktest cases (LLD-12.6 §4.7), run at boot by ktest_kernel.cpp: what the
// boot left behind, checked on the machine itself. The release kernel has none of them.
#include "boot.hpp"
#include "facts/facts.hpp"
#include "harts.hpp"
#include "kmem.hpp"
#include "ktest_kernel.hpp"
#include "objects.hpp"
#include "sv/ktables.hpp"
#include "time.hpp"

#include <kaos/bootfs/xxh64.hpp>
#include <kaos/ktest/ktest.hpp>

#if KAOS_DEBUG

namespace kaos::crucible {
namespace {

constexpr u64 kPage = 4096;

constexpr u64 down(u64 x)
{
	return x & ~(kPage - 1);
}
constexpr u64 up(u64 x)
{
	return (x + kPage - 1) & ~(kPage - 1);
}

struct Span {
	u64 lo, hi;
};

struct KernelPh {
	u64* table(u64 pa) { return static_cast<u64*>(phys_to_virt(pa)); }
	u64 take_table() { return 0; }
};

} // namespace
} // namespace kaos::crucible

using namespace kaos::crucible;

KTEST_CASE(boot, facts)
{
	const auto& f = *g_ktest_env.facts;
	REQUIRE(f.ram_count >= 1);
	CHECK(f.boot_index < f.hart_count);
	CHECK(f.harts[f.boot_index].hartid == f.boot_hart);
	CHECK(f.timebase_hz != 0);
	CHECK(f.cmdline_len < sizeof(f.cmdline));
	CHECK(f.dtb_size >= 40); // at least the FDT header
}

KTEST_CASE(boot, devicetree_copy)
{
	// Step 7: the blob in frames of its own, reachable through the direct map.
	const auto& f = *g_ktest_env.facts;
	REQUIRE(f.dtb_copy_pa != 0);
	CHECK(f.dtb_copy_pa % kPage == 0);
	CHECK(f.dtb_copy_pa != f.dtb_pa);
	const auto* copy = reinterpret_cast<const volatile u8*>(dmap_va(f.dtb_copy_pa));
	const u32 magic = u32(copy[0]) << 24 | u32(copy[1]) << 16 | u32(copy[2]) << 8 | copy[3];
	const u32 size = u32(copy[4]) << 24 | u32(copy[5]) << 16 | u32(copy[6]) << 8 | copy[7];
	CHECK(magic == 0xd00dfeedu);
	CHECK(size == f.dtb_size);
}

// LLD-02.4 §8.3, boot frame accounting: `frames_total` is the devicetree's RAM less every
// exclusion (the reserved ranges, the image, the blob, the initrd, the panic record), each
// rounded out to whole pages. After boot, what is in use stays within Ath-07 §4's budget: under
// 16 MiB plus the profile's arenas, of which the frame table (16 bytes a frame) is 4 MiB on a
// 1 GiB machine. The table grows with RAM, so the bound is 12 MiB plus the table and the arenas.
KTEST_CASE(mm, accounting)
{
	const auto& f = *g_ktest_env.facts;
	const auto& bm = *g_ktest_env.memory;
	Span ex[kaos::boot::MAX_RESERVED + 4] = {};
	u32 n = 0;
	auto add = [&](u64 base, u64 size) {
		if (size != 0) {
			ex[n++] = {down(base), up(base + size)};
		}
	};
	for (u32 i = 0; i < f.reserved_count; i++) {
		add(f.reserved[i].base, f.reserved[i].size);
	}
	add(bm.load_pa, bm.image_size);
	add(f.dtb_pa, f.dtb_size);
	add(f.initrd.base, f.initrd.size);
	add(f.panic_record_pa, f.panic_record_pa ? kPage : 0);
	for (u32 i = 1; i < n; i++) { // by start
		for (u32 j = i; j > 0 && ex[j].lo < ex[j - 1].lo; j--) {
			const Span t = ex[j];
			ex[j] = ex[j - 1];
			ex[j - 1] = t;
		}
	}
	u64 pages = 0;
	for (u32 r = 0; r < f.ram_count; r++) {
		const u64 lo = up(f.ram[r].base), hi = down(f.ram[r].base + f.ram[r].size);
		if (hi <= lo) {
			continue;
		}
		pages += (hi - lo) / kPage;
		u64 cut_to = lo; // exclusions within [lo, hi), merged as they come
		for (u32 i = 0; i < n; i++) {
			const u64 a = ex[i].lo > cut_to ? ex[i].lo : cut_to;
			const u64 b = ex[i].hi < hi ? ex[i].hi : hi;
			if (b > a) {
				pages -= (b - a) / kPage;
				cut_to = b;
			}
		}
	}
	CHECK_MSG(frames_total() == pages, "frames_total differs from the devicetree less exclusions");
	CHECK(frames_total() == bm.frames_total);
	CHECK(frames_free() <= frames_total());
	const u64 table_pages = up(frames_total() * 16) / kPage;
	const u64 arena_pages = objects_committed() / kPage;
	CHECK(arena_pages != 0);
	CHECK_MSG(frames_total() - frames_free() <= (u64{12} << 20) / kPage + table_pages + arena_pages,
	          "more than 12 MiB plus the frame table and arenas in use after boot");
}

KTEST_CASE(mm, frame_round_trip)
{
	const u64 before = frames_free();
	const u32 p = frame_alloc(true);
	REQUIRE(p != 0);
	CHECK(frames_free() == before - 1);
	auto* w = reinterpret_cast<volatile u64*>(dmap_va(u64(p) * kPage));
	bool zero = true;
	for (u32 i = 0; i < 512; i++) {
		zero = zero && w[i] == 0;
		w[i] = ~u64(i);
	}
	CHECK(zero);
	CHECK(w[511] == ~u64(511));
	frame_free(p);
	CHECK(frames_free() == before);
}

// LLD-02.4 §4.4: the contiguous pool is there, and gives a run at its alignment.
KTEST_CASE(mm, contiguous_pool)
{
	const auto& f = *g_ktest_env.facts;
	const u64 want = (f.opt.contig_mb == kaos::boot::NO_CONTIG ? 16U : f.opt.contig_mb) * u64{256};
	const u64 eighth = frames_total() / 8;
	const u64 got = g_ktest_env.memory->contig_pages;
	CHECK(got == want || (got < want && got + 512 > eighth));
	const u64 before = frames_free();
	const u32 p = run_alloc(6, {}, false);
	REQUIRE(p != 0);
	CHECK(p % 64 == 0 && frames_free() == before - 64);
	CHECK((KernelFrameWorld::frame(p)->pool >> 5) == u8(kaos::mem::Pool::Contig) || got == 0);
	run_free(p, 64);
	CHECK(frames_free() == before);
}

// §4.6: a frame of the attribute pool is not in the direct map, nor are the others of its 2 MiB;
// all come back when the kernel finds no memory elsewhere.
KTEST_CASE(mm, attribute_pool)
{
	if (!cache::facts().svpbmt) {
		return;
	}
	KernelPh ph;
	constexpr u32 kBlock = 512;
	const auto there = [&](u32 pfn) {
		return sv::ktranslate(kernel_root(), ph, dmap_va(u64(pfn) * kPage)).ok;
	};
	// The first of a gigabyte may split a leaf of the direct map, whose new table stays (Sv48).
	const u32 first = frame_alloc_within({}, true);
	REQUIRE(first != 0);
	frame_free(first);
	const u64 before = frames_free();
	const u32 p = frame_alloc_within({}, true), q = frame_alloc_within({}, true);
	REQUIRE(p != 0 && q != 0);
	const u32 block = p & ~(kBlock - 1);
	CHECK(frames_free() == before - 2);
	CHECK((q & ~(kBlock - 1)) == block); // the pool grows only when it is empty
	CHECK(!there(block) && !there(p) && !there(q) && !there(block + kBlock - 1));
	CHECK(there(block - 1) || block == g_first_pfn);
	CHECK(
	    !sv::ktranslate(kernel_root(), ph, layout::KVA_ATTR_WINDOW + this_core().index * MEGA).ok);
	frame_free(p);
	frame_free(q);
	CHECK(frames_free() == before && !there(p));
	// Every block of 2 MiB and more, the largest first: the pool's is the last to come.
	struct {
		u32 pfn;
		u8 order;
	} taken[200];
	u32 n = 0;
	bool found = false;
	for (u8 k = kaos::mem::kMaxOrder; k >= kaos::mem::kBlockOrder; k--) {
		while (n < 200) {
			const u32 b = run_alloc(k, {}, false);
			if (b == 0) {
				break;
			}
			found = found || (b <= block && block < b + (1U << k));
			taken[n++] = {b, k};
		}
	}
	CHECK_MSG(found, "the attribute pool kept a free block from an allocation");
	CHECK(there(block) && there(block + kBlock - 1));
	if (there(block)) {
		auto* w = reinterpret_cast<volatile u64*>(dmap_va(u64(block) * kPage));
		w[0] = 0x5AFE;
		CHECK(w[0] == 0x5AFE);
	}
	while (n > 0) {
		n--;
		run_free(taken[n].pfn, u64{1} << taken[n].order);
	}
	CHECK(frames_free() == before);
	CHECK(!attr_shrink());
	(void)cache::done(); // the count is for a device's stream (virtio-noncoherent.qtest)
}

// The image's three permissions in the kernel's own tables: text RX, rodata R, data RW, each
// global, at the load address's offsets.
KTEST_CASE(space, kernel_image)
{
	KernelPh ph;
	const u64 load = g_ktest_env.memory->load_pa;
	const auto at = [&](const char* p) {
		return load + u64(reinterpret_cast<uptr>(p) - reinterpret_cast<uptr>(__image_start));
	};
	const auto text = sv::ktranslate(kernel_root(), ph, reinterpret_cast<uptr>(__text_start));
	REQUIRE(text.ok);
	CHECK(text.pa == at(__text_start));
	CHECK((text.pte & (PTE_R | PTE_W | PTE_X | PTE_G)) == (PTE_R | PTE_X | PTE_G));
	const auto ro = sv::ktranslate(kernel_root(), ph, reinterpret_cast<uptr>(__rodata_start));
	REQUIRE(ro.ok);
	CHECK(ro.pa == at(__rodata_start));
	CHECK((ro.pte & (PTE_R | PTE_W | PTE_X | PTE_G)) == (PTE_R | PTE_G));
	const auto data = sv::ktranslate(kernel_root(), ph, reinterpret_cast<uptr>(__data_start));
	REQUIRE(data.ok);
	CHECK(data.pa == at(__data_start));
	CHECK((data.pte & (PTE_R | PTE_W | PTE_X | PTE_G)) == (PTE_R | PTE_W | PTE_G));
}

// LLD-01.1 §3.3: every core's stacks and record mapped RW, a guard below each; this code runs on
// core 0's own stack.
KTEST_CASE(space, percore_areas)
{
	KernelPh ph;
	const auto mapped = [&](uptr va) {
		const auto t = sv::ktranslate(kernel_root(), ph, va);
		return t.ok && (t.pte & (PTE_R | PTE_W | PTE_X | PTE_U)) == (PTE_R | PTE_W);
	};
	const auto guard = [&](uptr va) { return !sv::ktranslate(kernel_root(), ph, va).ok; };
	const u32 cores = g_ktest_env.facts->cores;
	for (u32 i = 0; i < cores; i++) {
		const uptr area = layout::percore(i);
		CHECK(guard(area) && guard(area + 0x5000) && guard(area + 0x7000) && guard(area + 0x9000));
		for (u32 page = 1; page < 5; page++) {
			CHECK(mapped(area + page * kPage));
		}
		CHECK(mapped(area + 0x6000));
		CHECK(mapped(area + 0x8000) == (i != 0));
		const Core& c = core_record(i);
		CHECK(c.index == i && c.self == reinterpret_cast<uptr>(&c));
		CHECK(c.kstack_top == area + 0x5000 && c.emergency_top == area + 0x7000);
	}
	const uptr here = reinterpret_cast<uptr>(__builtin_frame_address(0));
	CHECK(here > layout::percore(0) + 0x1000 && here < layout::percore(0) + 0x5000);
}

// The clock runs at the devicetree's rate: one second of ticks is 10^9 ns, give or take the
// rounding of `mult`; it never goes back.
KTEST_CASE(time, clock)
{
	const auto& clk = core_clock().clock();
	CHECK(clk.hz == g_ktest_env.facts->timebase_hz);
	CHECK(clk.shift == 32);
	const u64 s = kaos::core::time::ticks_to_ns(clk, clk.hz);
	CHECK(s >= 999'999'999 && s <= 1'000'000'001);
	u64 last = core_clock().now();
	for (int i = 0; i < 1000; i++) {
		const u64 t = core_clock().now();
		CHECK(t >= last);
		last = t;
	}
}

// The compare fires: armed 1 ms ahead, `wfi` (SIE is 0, STIE is 1) wakes when STIP rises, not
// before the deadline by the kernel's clock; take() lowers STIP.
KTEST_CASE(time, timer_fires)
{
	constexpr u64 kStip = u64{1} << 5;
	auto& clk = core_clock();
	const u64 start = clk.now();
	const u64 when = start + 1'000'000;
	clk.arm(when);
	u64 sip = 0;
	while (clk.now() < start + 1'000'000'000) {
		asm volatile("wfi");
		asm volatile("csrr %0, sip" : "=r"(sip));
		if (sip & kStip) {
			break;
		}
	}
	REQUIRE(sip & kStip);
	CHECK(clk.now() >= when);
	CHECK(clk.take());
	asm volatile("csrr %0, sip" : "=r"(sip));
	CHECK((sip & kStip) == 0);
	CHECK(clk.armed() == kaos::core::time::kNever);
}

// A stale take (the deadline moved later since the interrupt was raised) is not due and keeps
// the compare armed.
KTEST_CASE(time, stale_take)
{
	auto& clk = core_clock();
	const u64 later = clk.now() + 10'000'000'000;
	clk.arm(later);
	CHECK(!clk.take());
	CHECK(clk.armed() == later);
	clk.arm(kaos::core::time::kNever);
	CHECK(clk.armed() == kaos::core::time::kNever);
}

// selftest.qtest's control: with kaos.test.inject_failure=1 this case fails.
// XXH64 as this compiler builds it for this machine, against reference values (LLD-01.7 §8).
KTEST_CASE(bootfs, xxh64)
{
	static constinit u8 buf[100]{};
	for (u32 i = 0; i < sizeof buf; i++) {
		buf[i] = u8(i);
	}
	CHECK(kaos::bootfs::xxh64({buf, 0}, 0) == 0xEF46DB3751D8E999);
	CHECK(kaos::bootfs::xxh64({buf, 0}, 1) == 0xD5AFBA1336A3BE4B);
	CHECK(kaos::bootfs::xxh64({buf, 1}, 1) == 0x771917C7F6EE2451);
	CHECK(kaos::bootfs::xxh64({buf, 33}, 0) == 0x0C535D1ACAFB8EAD);
	CHECK(kaos::bootfs::xxh64({buf, 100}, 1) == 0x3D19A3A2098A7023);
}

KTEST_CASE(ktest, inject)
{
	CHECK_MSG(!g_ktest_env.inject_failure, "kaos.test.inject_failure=1");
}

#endif
