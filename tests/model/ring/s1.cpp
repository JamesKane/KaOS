// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// S1 (LLD-02.8 §8.2, `s1.*`): the ring of lib/ring, the REAL code, run by the checker. A port of
// Athanor's spikes/s1-ring/tests/RingModel.swift and RingTests.swift.
//
// One ring, a producer thread (T0) and a consumer thread (T1). Doorbells are kernel counters
// (0 wakes the consumer, 1 the producer). A sleeper reads its doorbell, then prepare_waits,
// then waits for the doorbell to rise above what it read: how a wait on a COUNTER bell avoids a
// lost ring. Entries carry (seq, ~seq): a stale or torn slot shows as a wrong payload, or, with
// plain slots, as a data race at the access.

#include "harness.hpp"
#include "kaos/check/checked_world.hpp"
#include "kaos/ring/ring.hpp"
#include "kaos/sync/native_world.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace {

using kaos::check::CheckedWorld;
using kaos::check::Model;
using kaos::check::Mutation;
using kaos::check::Region;
using kaos::check::Result;
using kaos::model::Case;
using kaos::ring::Consumer;
using kaos::ring::Producer;
using kaos::ring::RingFlaws;
using kaos::ring::Wait;
using u64 = std::uint64_t;
namespace layout = kaos::ring::layout;

struct Shape {
	const char* name;
	std::size_t slot_size = 8; // 8: one word per slot; 16 adds the torn-slot check
	std::size_t slot_count = 2;
	u64 entries = 3;
	u64 batch = 1;               // most entries the producer publishes at once
	u64 want_k = 1;              // entries the consumer waits for before waking (R.7)
	bool deadline = false;       // R.7: only a BATCHING waiter needs one; k = 1 models run without,
	                             // so a lost wakeup is not quietly rescued by a timeout
	bool plain_slots = false;    // [KaOS] slots as a plain region: a stale read is a data race
	bool early_timeouts = false; // [KaOS] LLD-02.8 §4.4
};

constexpr u64 kFormat = 7;

template <RingFlaws F> struct FlawedWorld : CheckedWorld {
	static constexpr RingFlaws ring_flaws = F;
};

struct Run {
	std::vector<u64> received;
	bool producer_broken = false;
	bool consumer_broken = false;
};

template <class W> Result check_ring(const Shape& shape, Mutation mutation = {})
{
	const std::size_t size = layout::slots + shape.slot_size * shape.slot_count;
	// Two regions, each its writer's (R.1). Both 128-aligned (Ath-02 §2's lines).
	auto alloc = [](std::size_t n) {
		return std::unique_ptr<std::byte, decltype(&std::free)>(
		    static_cast<std::byte*>(std::aligned_alloc(128, (n + 127) / 128 * 128)), &std::free);
	};
	auto pmem = alloc(size), cmem = alloc(size);
	std::byte* pbase = pmem.get();
	std::byte* cbase = cmem.get();
	std::vector<u64> scratch_p(shape.slot_size / 8 * 8), scratch_c(shape.slot_size / 8);
	Run run;
	const u64 n = shape.entries;

	auto producer = [&, pbase, cbase] {
		auto ring = Producer<W>::attach(pbase, size, cbase, size, shape.slot_size, kFormat);
		if (!ring) {
			kaos::check::expect(false, "producer attach refused");
			return;
		}
		u64 sent = 0;
		while (sent < n) {
			u64 space = ring->space();
			if (space == 0) {
				std::int64_t seen = kaos::check::kernel_load(1);
				if (ring->prepare_wait(1) == Wait::go) {
					continue;
				}
				kaos::check::kernel_wait_above(1, seen);
				ring->end_wait();
				continue;
			}
			u64 take = std::min({space, shape.batch, n - sent});
			for (u64 i = 0; i < take; ++i) {
				scratch_p[0] = sent + i + 1;
				if (shape.slot_size >= 16) {
					scratch_p[1] = ~(sent + i + 1);
				}
				ring->put(i, scratch_p.data());
			}
			if (ring->publish(take)) {
				kaos::check::kernel_add(0);
			}
			sent += take;
		}
		run.producer_broken = ring->broken();
	};

	auto consumer = [&, pbase, cbase] {
		auto ring = Consumer<W>::attach(cbase, size, pbase, size, shape.slot_size, kFormat);
		if (!ring) {
			kaos::check::expect(false, "consumer attach refused");
			return;
		}
		u64 got = 0;
		while (got < n) {
			u64 ready = ring->ready();
			if (ready > 0) {
				for (u64 i = 0; i < ready; ++i) {
					ring->get(i, scratch_c.data());
					u64 seq = scratch_c[0];
					u64 inverse = shape.slot_size >= 16 ? scratch_c[1] : ~seq;
					if (seq != got + i + 1 || inverse != ~seq) {
						kaos::check::expect(false, "entry " + std::to_string(got + i + 1) +
						                               " arrived as (" + std::to_string(seq) +
						                               ", " + std::to_string(inverse) +
						                               "): stale or torn slot");
					}
					run.received.push_back(seq);
				}
				got += ready;
				if (ring->release(ready)) {
					kaos::check::kernel_add(1);
				}
			} else {
				std::int64_t seen = kaos::check::kernel_load(0);
				if (ring->prepare_wait(shape.want_k) == Wait::go) {
					continue;
				}
				if (shape.deadline) {
					kaos::check::kernel_wait_above_or_timeout(0, seen);
				} else {
					kaos::check::kernel_wait_above(0, seen);
				}
				ring->end_wait();
			}
		}
		run.consumer_broken = ring->broken();
	};

	Model m;
	m.name = shape.name;
	if (shape.plain_slots) {
		m.regions.push_back(Region{{pbase, layout::slots}, 0, false, "producer"});
		m.regions.push_back(
		    Region{{pbase + layout::slots, size - layout::slots}, 0, true, "slots"});
	} else {
		m.regions.push_back(Region{{pbase, size}, 0, false, "producer"});
	}
	m.regions.push_back(Region{{cbase, size}, 1, false, "consumer"});
	m.counters = 2;
	m.early_timeouts = shape.early_timeouts;
	m.reset = [&] {
		run = Run{};
		run.received.reserve(16);
		// What each region's creator does before it is sealed (R.4): header and thresholds.
		Producer<W>::format(pbase, size, shape.slot_size, shape.slot_count, kFormat);
		Consumer<W>::format(cbase, size);
	};
	m.threads = {producer, consumer};
	m.final = [&](std::span<const bool> done,
	              std::span<const std::int64_t>) -> std::optional<std::string> {
		if (!done[0] || !done[1]) {
			return "stranded: done = [" + std::string(done[0] ? "T0 " : "") +
			       (done[1] ? "T1" : "") + "] after receiving " +
			       std::to_string(run.received.size()) + " of " + std::to_string(n);
		}
		if (run.received.size() != n) {
			return "received " + std::to_string(run.received.size()) + " of " + std::to_string(n);
		}
		if (run.producer_broken || run.consumer_broken) {
			return "a ring closed (R.8) with an honest peer";
		}
		return std::nullopt;
	};
	m.mutation = mutation;
	return kaos::check::check(m);
}

// R.8 without the checker: a hostile peer writes a cursor that runs past what fits.
template <class W> Result hostile()
{
	Result r;
	const std::size_t size = layout::slots + std::size_t{8} * 2;
	auto* p = static_cast<std::byte*>(std::aligned_alloc(128, 1024));
	auto* c = static_cast<std::byte*>(std::aligned_alloc(128, 1024));
	std::memset(p, 0, 1024);
	std::memset(c, 0, 1024);
	auto fail = [&](const char* why) {
		if (r.ok) {
			r.ok = false;
			r.failure = std::string("s1.hostile: ") + why;
		}
	};
	if (!Producer<W>::format(p, size, 8, 2, 1) || !Consumer<W>::format(c, size)) {
		fail("format refused");
	}
	auto producer = Producer<W>::attach(p, size, c, size, 8, 1);
	auto consumer = Consumer<W>::attach(c, size, p, size, 8, 1);
	if (!producer || !consumer) {
		fail("attach refused");
	}
	if (r.ok && producer && consumer) {
		if (producer->space() != 2 || consumer->ready() != 0) {
			fail("a fresh ring is not empty");
		}
		u64 bad_head = 5, bad_tail = 9;
		std::memcpy(c + layout::head, &bad_head, 8); // a hostile consumer: head 5 with tail 0
		if (producer->space() != 0 || !producer->broken()) {
			fail("the producer did not close on head > tail");
		}
		std::memcpy(p + layout::tail, &bad_tail, 8); // a hostile producer: tail 9
		if (consumer->ready() != 0 || !consumer->broken()) {
			fail("the consumer did not close on tail - head > count");
		}
		// R.3: wrong format, wrong slot size and a truncated region are refused.
		if (Producer<W>::attach(p, size, c, size, 8, 2)) {
			fail("a wrong format was accepted");
		}
		if (Producer<W>::attach(p, size, c, size, 16, 1)) {
			fail("a wrong slot size was accepted");
		}
		if (Producer<W>::attach(p, size - 8, c, size, 8, 1)) {
			fail("a truncated region was accepted");
		}
	}
	std::free(p);
	std::free(c);
	r.executions = 1;
	return r;
}

struct NoBoundCheck : kaos::sync::NativeWorld {
	static constexpr RingFlaws ring_flaws{.no_bound_check = true};
};

using Sound = CheckedWorld;
using NoRecheck = FlawedWorld<RingFlaws{.no_recheck = true}>;

Mutation drop(std::uint8_t t)
{
	Mutation m;
	m.drop_fences = t;
	return m;
}
Mutation relax_rel(std::uint8_t t)
{
	Mutation m;
	m.relax_releases = t;
	return m;
}
Mutation relax_acq(std::uint8_t t)
{
	Mutation m;
	m.relax_acquires = t;
	return m;
}

// Both directions of sleep: one slot, so the producer waits for space and the consumer for entries.
const Shape full_1slot{.name = "s1.full-1slot", .slot_count = 1, .entries = 2};
// Only the consumer ever sleeps.
const Shape consumer_only{.name = "s1.consumer-only-4slot", .slot_count = 4, .entries = 2};
const Shape wide{.name = "s1.wide-16byte", .slot_size = 16, .slot_count = 1, .entries = 2};
const Shape wide_plain{.name = "s1.wide-16byte-plain",
                       .slot_size = 16,
                       .slot_count = 1,
                       .entries = 2,
                       .plain_slots = true};

using E = Case::Expect;

// The case table: if it cannot be built, the run cannot start either.
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const Case cases[] = {
    {"s1.full-1slot", E::pass, [] { return check_ring<Sound>(full_1slot); }, nullptr, true},
    {"s1.batch-2slot", E::pass,
	 [] {
	     return check_ring<Sound>(
	         {.name = "s1.batch-2slot", .slot_count = 2, .entries = 2, .batch = 2});
     },
	 nullptr, true},
    {"s1.wide-16byte", E::pass, [] { return check_ring<Sound>(wide); }, nullptr, true},
    {"s1.wide-16byte-plain", E::pass, [] { return check_ring<Sound>(wide_plain); }, nullptr, true},
    {"s1.r7-deadline", E::pass,
	 [] {
	     return check_ring<Sound>({.name = "s1.r7-deadline",
		                           .slot_count = 4,
		                           .entries = 3,
		                           .want_k = 2,
		                           .deadline = true});
     },
	 nullptr, true},
    {"s1.r7-no-deadline.control", E::flaw,
	 [] {
	     return check_ring<Sound>(
	         {.name = "s1.r7-no-deadline", .slot_count = 4, .entries = 3, .want_k = 2});
     },
	 "stranded"},
    {"s1.consumer-only-4slot", E::pass, [] { return check_ring<Sound>(consumer_only); }, nullptr,
	 true},
    {"s1.early-timeouts", E::pass,
	 [] {
	     Shape s = full_1slot;
	     s.name = "s1.early-timeouts";
	     s.deadline = true;
	     s.early_timeouts = true;
	     return check_ring<Sound>(s);
     },
	 nullptr, true},
    {"s1.hostile", E::pass, [] { return hostile<kaos::sync::NativeWorld>(); }},
    // Deliberate breaks of Ath-02 §9: each MUST fail, for its reason.
    {"s1.full-1slot.flaw.no-producer-fence", E::flaw,
	 [] { return check_ring<Sound>(full_1slot, drop(1)); }, "stranded"},
    {"s1.full-1slot.flaw.no-consumer-fence", E::flaw,
	 [] { return check_ring<Sound>(full_1slot, drop(2)); }, "stranded"},
    {"s1.full-1slot.flaw.no-recheck", E::flaw, [] { return check_ring<NoRecheck>(full_1slot); },
	 "stranded"},
    {"s1.full-1slot.flaw.relaxed-publish", E::flaw,
	 [] { return check_ring<Sound>(full_1slot, relax_rel(1)); }, "stale or torn"},
    {"s1.full-1slot.flaw.relaxed-cursor-load", E::flaw,
	 [] { return check_ring<Sound>(full_1slot, relax_acq(2)); }, "stale or torn"},
    {"s1.consumer-only-4slot.flaw.no-producer-fence", E::flaw,
	 [] { return check_ring<Sound>(consumer_only, drop(1)); }, "stranded"},
    {"s1.consumer-only-4slot.flaw.no-consumer-fence", E::flaw,
	 [] { return check_ring<Sound>(consumer_only, drop(2)); }, "stranded"},
    {"s1.consumer-only-4slot.flaw.no-recheck", E::flaw,
	 [] { return check_ring<NoRecheck>(consumer_only); }, "stranded"},
    {"s1.wide-16byte-plain.flaw.relaxed-publish", E::flaw,
	 [] { return check_ring<Sound>(wide_plain, relax_rel(1)); }, "data race"},
    {"s1.wide-16byte-plain.flaw.relaxed-cursor-load", E::flaw,
	 [] { return check_ring<Sound>(wide_plain, relax_acq(2)); }, "data race"},
    {"s1.hostile.flaw.no-bound-check", E::flaw, [] { return hostile<NoBoundCheck>(); },
	 "did not close"},
    // KNOWN GAPS: these pass because the model has no load buffering.
    {"s1.gap.relaxed-head-release", E::gap,
	 [] { return check_ring<Sound>(full_1slot, relax_rel(2)); }},
    {"s1.gap.relaxed-head-acquire", E::gap,
	 [] { return check_ring<Sound>(full_1slot, relax_acq(1)); }},
};

} // namespace

int main(int argc, char** argv)
{
	try {
		return kaos::model::run_cases(argc, argv, cases);
	} catch (...) {
		std::fputs("s1: an exception ended the run\n", stderr);
		return 2;
	}
}
