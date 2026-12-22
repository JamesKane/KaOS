// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Tests of the checker itself (LLD-02.8 §8.3), apart from determinism (same_twice.cmake):
//   fiber.*    the fiber switch: a round trip, the floating-point control state each context
//              keeps, and a fiber dropped unfinished leaking nothing (ASan's fake stacks);
//   visited.*  the visited set against std::unordered_set, through many growths;
//   replay.*   a planted failure's replay string, fed back through KAOS_CHECK_REPLAY,
//              reproduces the same failure and the same trace.
// `<exe>` runs every test; `<exe> name...` runs those; `<exe> --list` prints the names. The
// exit status is the number of tests that failed.

#include "fiber.hpp"
#include "fingerprint_set.hpp"
#include "kaos/check/checked_world.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>
#include <x86intrin.h>

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define KAOS_TEST_ASAN 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__)
#define KAOS_TEST_ASAN 1
#endif

#ifdef KAOS_TEST_ASAN
// fiber.drop-no-leak needs fake stacks whatever ASAN_OPTIONS the environment sets by default.
extern "C" const char* __asan_default_options()
{
	return "detect_stack_use_after_return=1";
}
#endif

namespace {

using kaos::check::Fiber;
using kaos::check::Fingerprint;
using kaos::check::FingerprintSet;
using u64 = std::uint64_t;

// ---- a minimal runner ----------------------------------------------------------------------

int failures = 0;

void fail(const char* file, int line, const std::string& what)
{
	std::printf("  FAILED %s:%d: %s\n", file, line, what.c_str());
	++failures;
}

#define CHECK(cond)                                                                                \
	do {                                                                                           \
		if (!(cond))                                                                               \
			fail(__FILE__, __LINE__, #cond);                                                       \
	} while (0)
#define CHECK_MSG(cond, msg)                                                                       \
	do {                                                                                           \
		if (!(cond))                                                                               \
			fail(__FILE__, __LINE__, (msg));                                                       \
	} while (0)

// ---- fiber.round-trip ----------------------------------------------------------------------

struct Ping {
	u64 to_fiber = 0;
	u64 from_fiber = 0;
	int rounds = 0;
};

void ping_entry(void* arg)
{
	auto* p = static_cast<Ping*>(arg);
	// Values live across every switch: the callee-saved registers must come back intact.
	u64 sum = 0, product = 1, last = 0;
	for (int i = 0; i < p->rounds; ++i) {
		sum += p->to_fiber;
		product = product * 3 + p->to_fiber;
		last = p->to_fiber;
		p->from_fiber = p->to_fiber * 2 + 1;
		Fiber::yield();
	}
	p->from_fiber = sum ^ product ^ last;
}

void fiber_round_trip()
{
	Fiber f;
	for (int run = 0; run < 3; ++run) { // the same fiber restarted after finishing
		Ping p{.rounds = 1000};
		f.start(&ping_entry, &p);
		u64 sum = 0, product = 1, last = 0;
		for (int i = 0; i < p.rounds; ++i) {
			p.to_fiber = static_cast<u64>(i) * 7 + static_cast<u64>(run);
			CHECK(!f.resume());
			CHECK_MSG(p.from_fiber == p.to_fiber * 2 + 1,
			          "round " + std::to_string(i) + ": wrong reply");
			sum += p.to_fiber;
			product = product * 3 + p.to_fiber;
			last = p.to_fiber;
		}
		CHECK(f.resume()); // finishes
		CHECK(p.from_fiber == (sum ^ product ^ last));
		CHECK(f.resume()); // a finished fiber stays finished
	}
}

// ---- fiber.fp-control ----------------------------------------------------------------------
// x86-64 System V: MXCSR's control bits and the x87 control word are callee-saved; the switch
// keeps them per context, and a new fiber starts with the defaults (0x1F80, 0x037F).

constexpr std::uint32_t kMxcsrRounding = 0x6000; // RC, bits 13-14
constexpr std::uint16_t kX87Rounding = 0x0C00;   // RC, bits 10-11

std::uint16_t x87_cw()
{
	std::uint16_t cw;
	asm volatile("fnstcw %0" : "=m"(cw));
	return cw;
}
void set_x87_cw(std::uint16_t cw)
{
	asm volatile("fldcw %0" : : "m"(cw));
}

struct FpProbe {
	std::uint32_t mxcsr_at_start = 0;
	std::uint16_t x87_at_start = 0;
	std::uint32_t mxcsr_after_yield = 0;
	std::uint16_t x87_after_yield = 0;
};

void fp_entry(void* arg)
{
	auto* p = static_cast<FpProbe*>(arg);
	p->mxcsr_at_start = _mm_getcsr();
	p->x87_at_start = x87_cw();
	// Round down (01) in this fiber.
	_mm_setcsr((_mm_getcsr() & ~kMxcsrRounding) | 0x2000);
	set_x87_cw(
	    static_cast<std::uint16_t>((unsigned{x87_cw()} & ~unsigned{kX87Rounding}) | 0x0400u));
	Fiber::yield();
	p->mxcsr_after_yield = _mm_getcsr();
	p->x87_after_yield = x87_cw();
}

void fiber_fp_control()
{
	const std::uint32_t mxcsr0 = _mm_getcsr();
	const std::uint16_t x870 = x87_cw();
	// Round toward zero (11) in the caller.
	const std::uint32_t mine_mxcsr = (mxcsr0 & ~kMxcsrRounding) | 0x6000;
	const auto mine_x87 =
	    static_cast<std::uint16_t>((unsigned{x870} & ~unsigned{kX87Rounding}) | 0x0C00u);
	_mm_setcsr(mine_mxcsr);
	set_x87_cw(mine_x87);

	FpProbe p;
	Fiber f;
	f.start(&fp_entry, &p);
	CHECK(!f.resume());
	const std::uint32_t caller_mxcsr = _mm_getcsr();
	const std::uint16_t caller_x87 = x87_cw();
	CHECK(f.resume());
	const std::uint32_t caller_mxcsr2 = _mm_getcsr();
	const std::uint16_t caller_x872 = x87_cw();
	_mm_setcsr(mxcsr0);
	set_x87_cw(x870);

	CHECK_MSG((p.mxcsr_at_start & 0xFFC0) == 0x1F80,
	          "a new fiber does not start with the default MXCSR");
	CHECK_MSG(p.x87_at_start == 0x037F,
	          "a new fiber does not start with the default x87 control word");
	CHECK_MSG(caller_mxcsr == mine_mxcsr && caller_mxcsr2 == mine_mxcsr,
	          "the caller's MXCSR was not kept");
	CHECK_MSG(caller_x87 == mine_x87 && caller_x872 == mine_x87,
	          "the caller's x87 control word was not kept");
	CHECK_MSG((p.mxcsr_after_yield & kMxcsrRounding) == 0x2000,
	          "the fiber's MXCSR was not kept across a yield");
	CHECK_MSG((p.x87_after_yield & kX87Rounding) == 0x0400,
	          "the fiber's x87 control word was not kept across a yield");
}

// ---- fiber.drop-no-leak --------------------------------------------------------------------
// A model run the checker drops leaves its fiber unfinished. Under ASan each such fiber holds
// a fake stack, which only the fiber itself can release; before Fiber::abandon() every dropped
// run leaked one (one S2 case reached 10 GB). Drop many runs that hold frames with escaping
// locals (so they live on the fake stack), through both start() and ~Fiber(), and bound the
// growth of the resident set.

u64 resident_bytes()
{
	std::FILE* f = std::fopen("/proc/self/statm", "r");
	if (f == nullptr) {
		return 0;
	}
	unsigned long size = 0, resident = 0;
	// statm is the kernel's fixed format, and a short read returns 0 below.
	// NOLINTNEXTLINE(bugprone-unchecked-string-to-number-conversion)
	int n = std::fscanf(f, "%lu %lu", &size, &resident);
	std::fclose(f);
	return n == 2 ? static_cast<u64>(resident) * 4096 : 0;
}

// The frame's address escapes, so under ASan the frame lives on the fake stack.
void escape(std::byte* p)
{
	asm volatile("" : : "r"(p) : "memory");
}

[[gnu::noinline]] void park()
{
	for (;;) {
		Fiber::yield(); // never finishes: always dropped
	}
}

[[gnu::noinline]] void deep(int depth)
{
	std::array<std::byte, 2048> frame{};
	escape(frame.data());
	if (depth == 0) {
		park();
	} else {
		deep(depth - 1);
	}
	escape(frame.data());
}

void drop_entry(void*)
{
	deep(6);
}

void fiber_drop_no_leak()
{
	auto run_drops = [](int n) {
		Fiber reused;
		for (int i = 0; i < n; ++i) {
			reused.start(&drop_entry, nullptr); // drops the previous run
			CHECK(!reused.resume());
			CHECK(!reused.resume());
			if (i % 8 == 0) { // and through the destructor
				Fiber gone;
				gone.start(&drop_entry, nullptr);
				CHECK(!gone.resume());
			}
		}
	};
	run_drops(2000); // warm up: allocator pools, the first fake stacks
	const u64 before = resident_bytes();
	run_drops(20000);
	const u64 after = resident_bytes();
	const u64 grew = after > before ? after - before : 0;
	std::printf("  resident set: %llu MB before, %llu MB after 20000 + 2500 dropped runs\n",
	            static_cast<unsigned long long>(before >> 20),
	            static_cast<unsigned long long>(after >> 20));
	CHECK_MSG(before != 0, "cannot read /proc/self/statm");
	CHECK_MSG(grew < (u64{64} << 20), "dropped fibers leak: the resident set grew by " +
	                                      std::to_string(grew >> 20) + " MB");
}

// ---- visited.reference ---------------------------------------------------------------------

u64 splitmix(u64& s)
{
	u64 z = (s += 0x9E3779B97F4A7C15ull);
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
	return z ^ (z >> 31);
}

struct PairHash {
	std::size_t operator()(const std::pair<u64, u64>& p) const
	{
		return std::hash<u64>{}(p.first * 31 + p.second);
	}
};

void visited_reference()
{
	FingerprintSet set;
	std::unordered_set<std::pair<u64, u64>, PairHash> ref;
	std::vector<Fingerprint> inserted;
	u64 seed = 2026;
	// 1.5M operations: the set starts at 2^16 slots and doubles past a load of 0.7, so it grows
	// about five times. A third re-insert an earlier key; a quarter of the new keys share `a`
	// (the probe start) with an earlier key and differ only in `b`, so probe runs get long.
	for (int i = 0; i < 1'500'000; ++i) {
		u64 r = splitmix(seed);
		Fingerprint f;
		if (!inserted.empty() && r % 3 == 0) {
			f = inserted[splitmix(seed) % inserted.size()];
		} else if (!inserted.empty() && r % 4 == 1) {
			f = {inserted[splitmix(seed) % inserted.size()].a, splitmix(seed) | 1};
		} else {
			f = {splitmix(seed), splitmix(seed) | 1};
		}
		bool fresh = set.insert(f);
		bool ref_fresh = ref.insert({f.a, f.b}).second;
		if (fresh != ref_fresh) {
			fail(__FILE__, __LINE__,
			     "operation " + std::to_string(i) + ": the set and the reference disagree");
			return;
		}
		if (fresh) {
			inserted.push_back(f);
		}
	}
	CHECK(set.size() == ref.size());
	for (const Fingerprint& f : inserted) { // every key survived every growth
		if (set.insert(f)) {
			fail(__FILE__, __LINE__, "a key was lost in a growth");
			return;
		}
	}
	CHECK(set.size() == ref.size());
	std::printf("  %zu distinct keys\n", ref.size());
}

// ---- replay.* ------------------------------------------------------------------------------
// A planted failure: message passing with a relaxed flag, whose weak outcome the checker must
// find, once as a final-state failure and once as an `expect` violation in a thread.

using kaos::check::CheckedWorld;
using kaos::check::Model;
using kaos::check::Region;
using kaos::check::Result;
using kaos::sync::Order;

struct MpModel {
	alignas(64) std::array<std::byte, 64> words{};
	u64 r1 = 0, r2 = 0;
	Model model;

	explicit MpModel(bool as_violation)
	{
		std::byte* x = words.data();
		std::byte* f = words.data() + 8;
		model.name = as_violation ? "planted-violation" : "planted-final";
		model.regions.push_back(Region{words, -1, false, "w"});
		model.reset = [this] { r1 = r2 = 0; };
		model.threads = {
		    [x, f] {
			    CheckedWorld::store(x, 1, Order::relaxed);
			    CheckedWorld::store(f, 1, Order::relaxed);
		    },
		    [this, x, f, as_violation] {
			    r1 = CheckedWorld::load(f, Order::relaxed);
			    if (r1 == 1) {
				    r2 = CheckedWorld::load(x, Order::relaxed);
			    }
			    if (as_violation) {
				    kaos::check::expect(!(r1 == 1 && r2 == 0), "saw the flag without the data");
			    }
		    },
		};
		model.final = [this](std::span<const bool> done,
		                     std::span<const std::int64_t>) -> std::optional<std::string> {
			for (bool d : done) {
				if (!d) {
					return "stranded";
				}
			}
			if (r1 == 1 && r2 == 0) {
				return "weak outcome: the flag without the data";
			}
			return std::nullopt;
		};
	}
};

std::vector<std::string> lines_of(const std::string& s)
{
	std::vector<std::string> out;
	std::size_t from = 0;
	for (;;) {
		std::size_t nl = s.find('\n', from);
		out.push_back(s.substr(from, nl == std::string::npos ? std::string::npos : nl - from));
		if (nl == std::string::npos) {
			return out;
		}
		from = nl + 1;
	}
}

void replay_reproduces(bool as_violation)
{
	MpModel m(as_violation);
	// NOLINTNEXTLINE(concurrency-mt-unsafe): between runs, no other thread
	::unsetenv("KAOS_CHECK_REPLAY");
	Result first = kaos::check::check(m.model);
	CHECK_MSG(!first.ok, "the planted failure was not found");
	CHECK_MSG(!first.replay.empty(), "a failure without a replay string");
	if (first.ok || first.replay.empty()) {
		return;
	}

	// NOLINTNEXTLINE(concurrency-mt-unsafe): between runs, no other thread
	::setenv("KAOS_CHECK_REPLAY", first.replay.c_str(), 1);
	Result again = kaos::check::check(m.model);
	// NOLINTNEXTLINE(concurrency-mt-unsafe): between runs, no other thread
	::unsetenv("KAOS_CHECK_REPLAY");
	CHECK_MSG(!again.ok, "the replay did not fail");
	CHECK_MSG(again.executions == 1, "a replay ran more than one execution");
	CHECK_MSG(again.replay == first.replay, "the replay took other choices: " + again.replay);

	// first:  "<name>: <why>", the trace, "replay: KAOS_CHECK_REPLAY=<prefix>"
	// again:  "<name>: replay <prefix> -> <why>", the trace
	std::vector<std::string> a = lines_of(first.failure);
	std::vector<std::string> b = lines_of(again.failure);
	const std::string why = a[0].substr(m.model.name.size() + 2);
	const std::string replay_head = m.model.name + ": replay " + first.replay + " -> " + why;
	CHECK_MSG(b[0] == replay_head,
	          "a different failure: '" + b[0] + "', expected '" + replay_head + "'");
	CHECK_MSG(a.back() == "  replay: KAOS_CHECK_REPLAY=" + first.replay,
	          "no replay line in the report");
	a.erase(a.begin());
	a.pop_back();
	b.erase(b.begin());
	CHECK_MSG(!a.empty(), "a failure without a trace");
	CHECK_MSG(a == b, "the replay's trace differs from the failure's");
	std::printf("  replay %s: %s (%zu trace lines)\n", first.replay.c_str(), why.c_str(), a.size());
}

void replay_final()
{
	replay_reproduces(false);
}
void replay_violation()
{
	replay_reproduces(true);
}

// ---- bound.* ---------------------------------------------------------------------------------
// The preemption bound (§5.4's `.smoke`). A writes x = 1 then x = 2; B reads x twice. Every
// access is seq_cst, so the outcomes are exactly the interleavings. B sees 1 then 2 only as
// A1 B1 A2 B2: two preemptions, since A could have gone on after A1 and B after B1.

struct TwoStep {
	alignas(64) std::array<std::byte, 64> words{};
	u64 r1 = 0, r2 = 0;
	std::set<std::pair<u64, u64>> seen;
	Model model;

	TwoStep()
	{
		std::byte* x = words.data();
		model.name = "two-step";
		model.regions.push_back(Region{words, -1, false, "x"});
		model.reset = [this] { r1 = r2 = 0; };
		model.threads = {
		    [x] {
			    CheckedWorld::store(x, 1, Order::seq_cst);
			    CheckedWorld::store(x, 2, Order::seq_cst);
		    },
		    [this, x] {
			    r1 = CheckedWorld::load(x, Order::seq_cst);
			    r2 = CheckedWorld::load(x, Order::seq_cst);
		    },
		};
		model.final = [this](std::span<const bool>,
		                     std::span<const std::int64_t>) -> std::optional<std::string> {
			seen.insert({r1, r2});
			if (r1 == 1 && r2 == 2) {
				return "B saw both writes";
			}
			return std::nullopt;
		};
	}
};

void bound_needs_two()
{
	for (int k = 0; k <= 3; ++k) {
		TwoStep m;
		m.model.preemption_bound = static_cast<std::uint8_t>(k);
		Result r = kaos::check::check(m.model);
		CHECK_MSG(r.bound && *r.bound == k, "the result does not carry the bound");
		if (k < 2) {
			CHECK_MSG(r.ok, "bound " + std::to_string(k) + " found a two-preemption failure");
		} else {
			CHECK_MSG(!r.ok && r.failure.find("B saw both writes") != std::string::npos,
			          "bound " + std::to_string(k) + " missed the two-preemption failure");
			CHECK_MSG(r.failure.find("with --bound " + std::to_string(k)) != std::string::npos,
			          "the replay line does not name the bound");
		}
	}
	TwoStep m;
	Result r = kaos::check::check(m.model);
	CHECK_MSG(!r.ok && !r.bound, "the unbounded search missed it, or claims a bound");
}

void bound_zero_serial()
{
	// Bound 0: each thread runs until it ends, so B reads before A or after it.
	TwoStep m;
	kaos::check::set_bound_override(0); // the override beats the model's own (here: none)
	Result r = kaos::check::check(m.model);
	kaos::check::set_bound_override(std::nullopt);
	CHECK_MSG(r.ok, "bound 0 failed");
	const std::set<std::pair<u64, u64>> serial{{0, 0}, {2, 2}};
	CHECK_MSG(m.seen == serial,
	          "bound 0 saw " + std::to_string(m.seen.size()) + " outcomes, not 2");

	// Bound 1 adds exactly the one-switch outcomes: B between A's writes (1, 1), or A between
	// B's reads (0, 2). (0, 1) and (1, 2) each need a switch away and a switch back.
	TwoStep one;
	one.model.preemption_bound = 1;
	r = kaos::check::check(one.model);
	const std::set<std::pair<u64, u64>> single{{0, 0}, {2, 2}, {1, 1}, {0, 2}};
	CHECK_MSG(r.ok && one.seen == single, "bound 1 saw other outcomes than the four");

	// Unbounded: all six.
	TwoStep all;
	all.model.final = [&all](std::span<const bool>,
	                         std::span<const std::int64_t>) -> std::optional<std::string> {
		all.seen.insert({all.r1, all.r2});
		return std::nullopt;
	};
	r = kaos::check::check(all.model);
	CHECK_MSG(r.ok && all.seen.size() == 6,
	          "the unbounded search saw " + std::to_string(all.seen.size()) + " outcomes, not 6");
}

// ---- fence.* and word32.* ----------------------------------------------------------------------
// Message passing through relaxed accesses and the fences LLD-02.3's table seqlock names: a
// release fence before the flag's store, an acquire fence after its load. With both, the flag
// never comes without the data; drop either and the checker must find the weak outcome.

Result fenced_mp(bool release_fence, bool acquire_fence)
{
	alignas(64) std::array<std::byte, 64> words{};
	u64 r1 = 0, r2 = 0;
	std::byte* x = words.data();
	std::byte* f = words.data() + 8;
	Model m;
	m.name = "fenced-mp";
	m.regions.push_back(Region{words, -1, false, "w"});
	m.reset = [&] { r1 = r2 = 0; };
	m.threads = {
	    [=] {
		    CheckedWorld::store(x, 1, Order::relaxed);
		    if (release_fence) {
			    CheckedWorld::fence(Order::release);
		    }
		    CheckedWorld::store(f, 1, Order::relaxed);
	    },
	    [&, x, f] {
		    r1 = CheckedWorld::load(f, Order::relaxed);
		    if (acquire_fence) {
			    CheckedWorld::fence(Order::acquire);
		    }
		    if (r1 == 1) {
			    r2 = CheckedWorld::load(x, Order::relaxed);
		    }
	    },
	};
	m.final = [&](std::span<const bool>,
	              std::span<const std::int64_t>) -> std::optional<std::string> {
		if (r1 == 1 && r2 == 0) {
			return "weak outcome: the flag without the data";
		}
		return std::nullopt;
	};
	return kaos::check::check(m);
}

void fence_mp()
{
	CHECK_MSG(fenced_mp(true, true).ok, "both fences, and still the flag without the data");
	CHECK_MSG(!fenced_mp(false, true).ok, "no release fence, and no weak outcome found");
	CHECK_MSG(!fenced_mp(true, false).ok, "no acquire fence, and no weak outcome found");
}

// A release fence also orders a later relaxed read-modify-write (the flag as a counter).
void fence_rmw()
{
	alignas(64) std::array<std::byte, 64> words{};
	u64 r1 = 0, r2 = 0;
	std::byte* x = words.data();
	std::byte* f = words.data() + 8;
	Model m;
	m.name = "fenced-rmw";
	m.regions.push_back(Region{words, -1, false, "w"});
	m.reset = [&] { r1 = r2 = 0; };
	m.threads = {
	    [=] {
		    CheckedWorld::store(x, 1, Order::relaxed);
		    CheckedWorld::fence(Order::release);
		    CheckedWorld::fetch_add(f, 1, Order::relaxed);
	    },
	    [&, x, f] {
		    r1 = CheckedWorld::load(f, Order::acquire);
		    if (r1 == 1) {
			    r2 = CheckedWorld::load(x, Order::relaxed);
		    }
	    },
	};
	m.final = [&](std::span<const bool>,
	              std::span<const std::int64_t>) -> std::optional<std::string> {
		return r1 == 1 && r2 == 0 ? std::optional<std::string>("weak") : std::nullopt;
	};
	CHECK_MSG(kaos::check::check(m).ok,
	          "a fenced relaxed fetch_add did not carry the fence's view");
}

// Two 32-bit counts in one word (an object header's refs and owner): each thread's adds and
// stores land in its lane only, whatever the interleaving.
void word32_lanes()
{
	alignas(64) std::array<std::byte, 64> words{};
	auto* lo = reinterpret_cast<std::uint32_t*>(words.data());
	auto* hi = lo + 1;
	Model m;
	m.name = "word32-lanes";
	m.regions.push_back(Region{words, -1, false, "w"});
	m.reset = [lo, hi] {
		*lo = 0xFFFF'FFFF; // the add below wraps in its lane: no carry into the other
		*hi = 7;
	};
	m.threads = {
	    [lo] {
		    CheckedWorld::fetch_add32(lo, 1, Order::relaxed);
		    CheckedWorld::fetch_add32(lo, 5, Order::acq_rel);
	    },
	    [hi] {
		    CheckedWorld::store32(hi, 40, Order::release);
		    CheckedWorld::fetch_add32(hi, 2, Order::relaxed);
	    },
	    [lo, hi] {
		    const std::uint32_t a = CheckedWorld::load32(lo, Order::acquire);
		    const std::uint32_t b = CheckedWorld::load32(hi, Order::relaxed);
		    kaos::check::expect(a == 0xFFFF'FFFF || a == 0 || a == 5, "lane 0 torn");
		    kaos::check::expect(b == 7 || b == 40 || b == 42, "lane 1 torn");
	    },
	};
	m.final = [&](std::span<const bool>,
	              std::span<const std::int64_t>) -> std::optional<std::string> {
		const u64 w = kaos::check::peek(words.data());
		if (w != (u64{42} << 32 | 5)) {
			return "word " + std::to_string(w);
		}
		return std::nullopt;
	};
	const Result r = kaos::check::check(m);
	CHECK_MSG(r.ok, "the 32-bit lanes interfered: " + r.failure);
}

// ---- the table ------------------------------------------------------------------------------

struct Test {
	const char* name;
	void (*run)();
};

// A counter the model does not have is a violation in every build, not a write past the array.
void counter_range()
{
	for (const int counter : {-1, 1}) {
		for (const bool wait : {false, true}) {
			kaos::check::Model m;
			m.name = "check.counter-range";
			m.counters = 1;
			m.reset = [] {};
			m.threads = {[counter, wait] {
				if (wait) {
					kaos::check::kernel_wait_above(counter, 0);
				} else {
					kaos::check::kernel_add(counter);
				}
			}};
			const kaos::check::Result r = kaos::check::check(m);
			CHECK_MSG(!r.ok, "a counter out of range was accepted");
		}
	}
}

// The CMake registration reads these names (lines of the form `    {"<name>", &`).
const Test kTests[] = {
    {"fiber.round-trip", &fiber_round_trip},
    {"fiber.fp-control", &fiber_fp_control},
    {"fiber.drop-no-leak", &fiber_drop_no_leak},
    {"visited.reference", &visited_reference},
    {"replay.final", &replay_final},
    {"replay.violation", &replay_violation},
    {"bound.needs-two", &bound_needs_two},
    {"bound.zero-serial", &bound_zero_serial},
    {"counter.range", &counter_range},
    {"fence.mp", &fence_mp},
    {"fence.rmw", &fence_rmw},
    {"word32.lanes", &word32_lanes},
};

} // namespace

int main(int argc, char** argv)
{
	if (argc > 1 && std::strcmp(argv[1], "--list") == 0) {
		for (const Test& t : kTests) {
			std::printf("%s\n", t.name);
		}
		return 0;
	}
	int failed = 0, ran = 0;
	for (const Test& t : kTests) {
		if (argc > 1) {
			bool wanted = false;
			for (int k = 1; k < argc; ++k) {
				wanted |= std::strcmp(argv[k], t.name) == 0;
			}
			if (!wanted) {
				continue;
			}
		}
		++ran;
		std::printf("TEST %s\n", t.name);
		std::fflush(stdout);
		failures = 0;
		t.run();
		std::printf("TEST %s %s\n", t.name, failures == 0 ? "OK" : "FAILED");
		std::fflush(stdout);
		if (failures != 0) {
			++failed;
		}
	}
	if (argc > 1 && ran == 0) {
		std::fprintf(stderr, "no test named %s\n", argv[1]);
		return 1;
	}
	return failed;
}
