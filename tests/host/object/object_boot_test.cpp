// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-02.3 for M4.boot on the host: every §4.16 debug check failing for its own reason, the boot
// profile's overrides from a devicetree and a command line (§4.15), and the QEMU self-test's
// work (§8.3) on four threads. KAOS_OBJECT_BOOT_FLAW: 1 part 2 runs whatever the pins, 2 the
// last unpin forgets it.
#include "../support/fdt_builder.hpp"
#include "object/boot_profile.hpp"
#include "object/stress.hpp"

#include <cstdlib>
#include <cstring>
#include <kaos/ktest/ktest.hpp>
#include <kaos/sync/native_world.hpp>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace kaos::object;
namespace core = kaos::core::object;

namespace {

#ifndef KAOS_OBJECT_BOOT_FLAW
#define KAOS_OBJECT_BOOT_FLAW 0
#endif

thread_local DebugCore t_debug;
thread_local const char* t_failed;
thread_local u32 t_core;

struct DebugHostWorld : kaos::sync::NativeWorld {
	using Native = kaos::sync::NativeWorld;
	static constexpr PinFlaws pin_flaws{
	    .free_ignoring_pins = KAOS_OBJECT_BOOT_FLAW == 1,
	    .skip_part2_on_last_unpin = KAOS_OBJECT_BOOT_FLAW == 2,
	};
	static u64 table_frame_alloc()
	{
		void* p = std::aligned_alloc(4096, 4096);
		std::memset(p, 0, 4096);
		return reinterpret_cast<u64>(p);
	}
	static void* table_frame(u64 f) { return reinterpret_cast<void*>(f); }
	static void table_frame_free(u64 f) { std::free(reinterpret_cast<void*>(f)); }
	static u64 pin_limit() { return 0xFFFF - pin_headroom(4); }
	static u32 core() { return t_core; }

	static DebugCore& debug_core() { return t_debug; }
	static void debug_max32(u32* p, u32 v)
	{
		std::atomic_ref<u32> a(*p);
		u32 old = a.load(std::memory_order_relaxed);
		while (old < v && !a.compare_exchange_weak(old, v, std::memory_order_relaxed)) {
		}
	}
	static void debug_failed(const char* what, const ObjectHeader*)
	{
		if (t_failed == nullptr) {
			t_failed = what;
		}
	}
	static void lock(void* p, u32 rank)
	{
		note_lock<DebugHostWorld>(p, rank);
		Native::lock(p);
	}
	static void lock(void* p) { lock(p, kRankLeaf); }
	static void unlock(void* p)
	{
		note_unlock<DebugHostWorld>(p);
		Native::unlock(p);
	}
};
static_assert(DebugWorld<DebugHostWorld> && ObjectWorld<DebugHostWorld>);
static_assert(!DebugWorld<kaos::sync::NativeWorld>);
using W = DebugHostWorld;
using HostKinds = core::Kinds<W>;
using HostKernel = Kernel<W, HostKinds>;

constexpr u8 kMem = u8(Kind::memory);
constexpr u32 kAll = kRightGrant | kRightDestroy | kRightInspect | kRightManage;

// A kernel with every arena at `slots` slots.
struct Machine {
	HostKernel k;
	ArenaDesc arenas[kArenaCount]{};
	ReclaimQueue reclaim[4]{};
	std::vector<void*> memory;

	explicit Machine(u32 slots)
	{
		for (u32 i = 0; i < kArenaCount; i++) {
			const std::size_t bytes = std::size_t{slots} * kRules[i].slot_bytes;
			void* m = std::aligned_alloc(4096, (bytes + 4095) / 4096 * 4096);
			std::memset(m, 0, bytes);
			memory.push_back(m);
			arenas[i].kind = u8(kArenaKinds[i]);
			arenas[i].slot_bytes = kRules[i].slot_bytes;
			arenas[i].capacity = slots;
			arenas[i].base = reinterpret_cast<u64>(m);
			k.arenas[u8(kArenaKinds[i])] = &arenas[i];
		}
		k.reclaim = reclaim;
		k.cores = 4;
	}
	Machine(const Machine&) = delete;
	Machine& operator=(const Machine&) = delete;
	~Machine()
	{
		for (void* m : memory) {
			std::free(m);
		}
	}
};

std::string failure()
{
	std::string s = t_failed ? t_failed : "";
	t_failed = nullptr;
	return s;
}

} // namespace

KTEST_CASE(object_boot, debug_checks)
{
	Machine m(64);
	KoidBlock kb;
	CapTable t;
	REQUIRE(table_init<W>(t) == Status::ok);
	t_debug = {};
	u64 h = 0;
	REQUIRE(m.k.create(kMem, 0, [](ObjectHeader&) {}, kAll, t, kb, h) == Status::ok);
	step_end<W>();
	CHECK(failure().empty() && t_debug.pins_held == 0 && t_debug.locks_held == 0);
	{
		// Rules 3 to 5: a pin held at the step's end.
		HostKernel::Pinned p;
		REQUIRE(m.k.lookup(t, h, kMem, 0, p) == Status::ok);
		CHECK(t_debug.pins_held == 1);
		step_end<W>();
		CHECK(failure() == "a pin crosses a step");
		// Rule 6: kP pins of one object are allowed, one more is not; and max_pins says so.
		HostKernel::Pinned more[kP];
		for (u32 i = 0; i + 1 < kP; i++) {
			REQUIRE(m.k.lookup(t, h, kMem, 0, more[i]) == Status::ok);
		}
		CHECK(failure().empty());
		REQUIRE(m.k.lookup(t, h, kMem, 0, more[kP - 1]) == Status::ok);
		CHECK(failure() == "more than kP pins of one object in a step");
		CHECK(p.obj->meta >> 16 == kP + 1 && meta_kind(p.obj->meta) == kMem);
	}
	step_end<W>();
	CHECK(failure().empty() && t_debug.pins_held == 0);

	// A refused pin is not counted.
	ObjectHeader& o = m.k.header(kMem, 1);
	CHECK(m.k.try_pin(o, 99) == PinResult::gone && t_debug.pins_held == 0);
	note_unpin<W>(o);
	CHECK(failure() == "an unpin of an object this core has not pinned");

	// Seventeen objects in one step.
	{
		std::vector<HostKernel::Pinned> pins(kDebugStepObjects + 1);
		for (u32 i = 0; i < pins.size(); i++) {
			u64 hi = 0;
			REQUIRE(m.k.create(kMem, 0, [](ObjectHeader&) {}, kAll, t, kb, hi) == Status::ok);
			CHECK(failure().empty());
			REQUIRE(m.k.lookup(t, hi, kMem, 0, pins[i]) == Status::ok);
		}
		CHECK(failure() == "a step pins more than 16 objects");
	}
	(void)failure();
	t_debug = {};

	// §7.1: ranks rise. A leaf under the table lock is right; the table lock under a leaf, and
	// two leaves, are not.
	u64 a = 0, b = 0;
	W::lock(&a, kRankTable);
	W::lock(&b);
	CHECK(failure().empty() && t_debug.locks_held == 2);
	step_end<W>();
	CHECK(failure() == "a lock crosses a step");
	W::unlock(&a);
	W::unlock(&b);
	CHECK(failure().empty() && t_debug.locks_held == 0);
	W::lock(&b);
	note_lock<W>(&a, kRankTable);
	CHECK(failure() == "a lock taken out of rank order");
	note_lock<W>(&a, kRankLeaf);
	CHECK(failure() == "a lock taken out of rank order");
	W::unlock(&b);
	note_unlock<W>(&a);
	CHECK(failure() == "an unlock of a lock this core does not hold");
	table_release<W>(t);
}

KTEST_CASE(object_boot, overrides)
{
	const std::vector<u8> blob = kaos::test::FdtBuilder()
	                                 .begin("")
	                                 .begin("chosen")
	                                 .u32s("kaos,arena-memory", {5000})
	                                 .u32s("kaos,arena-badge", {0, 9000})
	                                 .u32s("kaos,arena-line", {1, 2, 3})
	                                 .u32s("kaos,arena-nosuch", {7})
	                                 .end()
	                                 .end()
	                                 .finish();
	kaos::fdt::Blob b;
	REQUIRE(kaos::fdt::Blob::open(blob, b) == kaos::fdt::Error::Ok);
	ProfileInput in{};
	in.ram_bytes = u64{2} << 30;
	in.cores = 4;
	std::vector<std::string> bad;
	const auto note = [&](kstd::StrView w) { bad.emplace_back(w.data(), w.size()); };
	core::read_chosen_overrides(b, in, note);
	core::read_cmdline_overrides(
	    "kaos.vm=sv39  kaos.arena.memory=6000 kaos.arena.nosuch=1 kaos.arena.line=x", in, note);
	const Profile p = profile(in);
	CHECK(p.capacity[arena_slot(Kind::memory)] == 6000); // the command line wins
	CHECK(p.capacity[arena_slot(Kind::badge)] == 9000);
	CHECK(p.capacity[arena_slot(Kind::line)] == 256); // neither could be used
	const std::vector<std::string> want{"kaos,arena-line", "kaos.arena.nosuch=1",
	                                    "kaos.arena.line=x"};
	CHECK(bad == want);
}

KTEST_CASE(object_boot, stress)
{
	constexpr u32 kThreads = 4, kRounds = 400;
	auto m = std::make_unique<Machine>(256);
	auto s = std::make_unique<core::Stress<W>>(m->k);
	REQUIRE(s->begin());
	KoidBlock koids[kThreads];
	core::StressCore c[kThreads];
	const char* debug[kThreads] = {};
	std::vector<std::thread> threads;
	threads.reserve(kThreads);
	for (u32 i = 0; i < kThreads; i++) {
		threads.emplace_back([&, i] {
			t_core = i;
			t_debug = {};
			t_failed = nullptr;
			c[i].koids = &koids[i];
			for (u32 r = 0; r < kRounds; r++) {
				s->round(i, c[i]);
			}
			debug[i] = t_failed;
		});
	}
	for (std::thread& t : threads) {
		t.join();
	}
	t_debug = {};
	s->end(c[0]);
	for (u32 i = 0; i < kThreads; i++) {
		CHECK_MSG(c[i].failed == nullptr, c[i].failed);
		CHECK_MSG(debug[i] == nullptr, debug[i]);
		CHECK(c[i].creates == u64{kRounds} * kArenaCount && c[i].pins > 3 * c[i].creates);
	}
	u64 ended = 0, gone = 0;
	for (const core::StressCore& x : c) {
		ended += x.ended_pinned;
		gone += x.gone;
	}
	CHECK(ended > 0 && gone > 0); // the threads met
	// Slots were reused: far more objects were made than an arena holds.
	for (const ArenaDesc& a : m->arenas) {
		CHECK(a.hwm <= a.capacity && a.capacity < kThreads * kRounds);
	}
}
