// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The litmus suite (LLD-02.8 §8.1): the checker's own controls, run before any scenario. Where
// a weak outcome is allowed it MUST be found; where it is forbidden it MUST NOT be. Athanor's
// S1 step 1, plus the coherence, RMW, release-sequence, IRIW, plain-region and deadline rows.

#include "harness.hpp"
#include "kaos/check/checked_world.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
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
using kaos::sync::Order;
using M = CheckedWorld;
using u64 = std::uint64_t;

struct Cells {
	u64 r1 = 0, r2 = 0, r3 = 0, r4 = 0;
};

struct alignas(128) Memory {
	std::array<std::byte, 128> words; // x at +0, y at +8, f at +16, c at +24
	std::array<std::byte, 64> plain;  // a plain region (§4.3)
};

using Threads = std::vector<std::function<void()>>;

// Runs `threads` over the shared words; `weak` says whether the outcome under test happened.
Result litmus(const char* name, const std::function<Threads(std::byte*, std::byte*, Cells&)>& build,
              const std::function<bool(const Cells&, std::byte*)>& weak, Mutation mutation = {},
              bool with_plain = false, int counters = 0)
{
	auto mem = std::make_unique<Memory>();
	Cells cells;
	std::byte* base = mem->words.data();
	std::byte* plain = mem->plain.data();
	Model m;
	m.name = name;
	m.regions.push_back(Region{mem->words, -1, false, "w"});
	if (with_plain) {
		m.regions.push_back(Region{mem->plain, -1, true, "plain"});
	}
	m.counters = counters;
	m.reset = [&] { cells = {}; };
	m.threads = build(base, plain, cells);
	m.final = [&](std::span<const bool> done,
	              std::span<const std::int64_t>) -> std::optional<std::string> {
		for (std::size_t i = 0; i < done.size(); ++i) {
			if (!done[i]) {
				return "stranded: T" + std::to_string(i);
			}
		}
		if (weak(cells, base)) {
			return "weak outcome r1=" + std::to_string(cells.r1) +
			       " r2=" + std::to_string(cells.r2) + " r3=" + std::to_string(cells.r3) +
			       " r4=" + std::to_string(cells.r4);
		}
		return std::nullopt;
	};
	m.mutation = mutation;
	return kaos::check::check(m);
}

u64 final_word(std::byte* base, int k)
{
	return kaos::check::peek(base + std::uint64_t{8} * k);
}

// Message passing: data, then a flag; a reader that sees the flag must see the data.
Result mp(Order flag, Order read, Mutation mutation = {})
{
	return litmus(
	    "MP",
	    [=](std::byte* b, std::byte*, Cells& c) -> Threads {
		    std::byte *x = b, *y = b + 8;
		    return {[=] {
			            M::store(x, 1, Order::relaxed);
			            M::store(y, 1, flag);
		            },
			        [=, &c] {
			            c.r1 = M::load(y, read);
			            if (c.r1 == 1) {
				            c.r2 = M::load(x, Order::relaxed);
			            }
		            }};
	    },
	    [](const Cells& c, std::byte*) { return c.r1 == 1 && c.r2 == 0; }, mutation);
}

// Store buffering: each side writes its own word, then reads the other's.
Result sb(bool fences, Mutation mutation = {})
{
	return litmus(
	    "SB",
	    [=](std::byte* b, std::byte*, Cells& c) -> Threads {
		    std::byte *x = b, *y = b + 8;
		    return {[=, &c] {
			            M::store(x, 1, Order::relaxed);
			            if (fences) {
				            M::fence(Order::seq_cst);
			            }
			            c.r1 = M::load(y, Order::relaxed);
		            },
			        [=, &c] {
			            M::store(y, 1, Order::relaxed);
			            if (fences) {
				            M::fence(Order::seq_cst);
			            }
			            c.r2 = M::load(x, Order::relaxed);
		            }};
	    },
	    [](const Cells& c, std::byte*) { return c.r1 == 0 && c.r2 == 0; }, mutation);
}

Result iriw(bool fences)
{
	return litmus(
	    "IRIW",
	    [=](std::byte* b, std::byte*, Cells& c) -> Threads {
		    std::byte *x = b, *y = b + 8;
		    return {[=] { M::store(x, 1, Order::relaxed); },
			        [=] { M::store(y, 1, Order::relaxed); },
			        [=, &c] {
			            c.r1 = M::load(x, Order::acquire);
			            if (fences) {
				            M::fence(Order::seq_cst);
			            }
			            c.r2 = M::load(y, Order::acquire);
		            },
			        [=, &c] {
			            c.r3 = M::load(y, Order::acquire);
			            if (fences) {
				            M::fence(Order::seq_cst);
			            }
			            c.r4 = M::load(x, Order::acquire);
		            }};
	    },
	    [](const Cells& c, std::byte*) {
		    return c.r1 == 1 && c.r2 == 0 && c.r3 == 1 && c.r4 == 0;
	    });
}

// Plain data, then a flag; the reader that sees the flag reads the data with a plain load.
Result plain_mp(Order flag)
{
	return litmus(
	    "plain MP",
	    [=](std::byte* b, std::byte* p, Cells& c) -> Threads {
		    std::byte* f = b + 16;
		    return {[=] {
			            u64 v = 42;
			            M::copy(p, &v, 8);
			            M::store(f, 1, flag);
		            },
			        [=, &c] {
			            c.r1 = M::load(f, Order::acquire);
			            if (c.r1 == 1) {
				            M::copy(&c.r2, p, 8);
			            }
		            }};
	    },
	    [](const Cells& c, std::byte*) { return c.r1 == 1 && c.r2 != 42; }, {}, true);
}

Mutation drop(std::uint8_t fences)
{
	Mutation m;
	m.drop_fences = fences;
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

using E = Case::Expect;

// The case table: if it cannot be built, the run cannot start either.
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const Case cases[] = {
    {"mp.relaxed", E::flaw, [] { return mp(Order::relaxed, Order::relaxed); }, "weak outcome"},
    {"mp.release-relaxed-read", E::flaw, [] { return mp(Order::release, Order::relaxed); },
	 "weak outcome"},
    {"mp.release-acquire", E::pass, [] { return mp(Order::release, Order::acquire); }, nullptr,
	 true},
    {"mp.relax-releases", E::flaw, [] { return mp(Order::release, Order::acquire, relax_rel(1)); },
	 "weak outcome"},
    {"mp.relax-acquires", E::flaw, [] { return mp(Order::release, Order::acquire, relax_acq(2)); },
	 "weak outcome"},
    {"sb.no-fences", E::flaw, [] { return sb(false); }, "weak outcome"},
    {"sb.fences", E::pass, [] { return sb(true); }, nullptr, true},
    {"sb.drop-fence-t0", E::flaw, [] { return sb(true, drop(1)); }, "weak outcome"},
    {"sb.drop-fence-t1", E::flaw, [] { return sb(true, drop(2)); }, "weak outcome"},
    {"co.rr", E::pass,
	 [] {
	     Result r = litmus(
	         "CoRR",
	         [](std::byte* b, std::byte*, Cells& c) -> Threads {
		         return {[=] {
			                 M::store(b, 1, Order::relaxed);
			                 M::store(b, 2, Order::relaxed);
		                 },
				         [=, &c] {
			                 c.r1 = M::load(b, Order::relaxed);
			                 c.r2 = M::load(b, Order::relaxed);
		                 }};
	         },
	         [](const Cells& c, std::byte*) { return c.r1 == 2 && c.r2 == 1; });
	     if (r.ok && r.finals < 2) {
		     r.ok = false;
		     r.failure = "CoRR: the other outcomes must exist";
	     }
	     return r;
     }},
    {"co.wr", E::pass,
	 [] {
	     return litmus(
	         "CoWR",
	         [](std::byte* b, std::byte*, Cells& c) -> Threads {
		         return {[=, &c] {
			                 M::store(b, 1, Order::relaxed);
			                 c.r1 = M::load(b, Order::relaxed);
		                 },
				         [=] { M::store(b, 2, Order::relaxed); }};
	         },
	         [](const Cells& c, std::byte*) { return c.r1 == 0; });
     },
	 nullptr, true},
    {"co.rw", E::pass,
	 [] {
	     return litmus(
	         "CoRW",
	         [](std::byte* b, std::byte*, Cells& c) -> Threads {
		         return {[=, &c] {
			                 c.r1 = M::load(b, Order::relaxed);
			                 M::store(b, 1, Order::relaxed);
		                 },
				         [=] { M::store(b, 2, Order::relaxed); }};
	         },
	         [](const Cells& c, std::byte* b) { return c.r1 == 2 && final_word(b, 0) == 2; });
     },
	 nullptr, true},
    {"co.ww", E::pass,
	 [] {
	     return litmus(
	         "CoWW",
	         [](std::byte* b, std::byte*, Cells&) -> Threads {
		         return {[=] {
			         M::store(b, 1, Order::relaxed);
			         M::store(b, 2, Order::relaxed);
		         }};
	         },
	         [](const Cells&, std::byte* b) { return final_word(b, 0) == 1; });
     },
	 nullptr, true},
    {"rmw.atomic", E::pass,
	 [] {
	     return litmus(
	         "RMW",
	         [](std::byte* b, std::byte*, Cells&) -> Threads {
		         std::byte* c = b + 24;
		         return {[=] { M::fetch_add(c, 1, Order::relaxed); },
				         [=] { M::fetch_add(c, 1, Order::relaxed); }};
	         },
	         [](const Cells&, std::byte* b) { return final_word(b, 3) != 2; });
     },
	 nullptr, true},
    {"rmw.fetch-max", E::pass,
	 [] {
	     return litmus(
	         "fetch_max",
	         [](std::byte* b, std::byte*, Cells&) -> Threads {
		         std::byte* c = b + 24;
		         return {[=] { M::fetch_max(c, 5, Order::relaxed); },
				         [=] { M::fetch_max(c, 3, Order::relaxed); }};
	         },
	         [](const Cells&, std::byte* b) { return final_word(b, 3) != 5; });
     },
	 nullptr, true},
    {"rmw.fetch-or-and", E::pass,
	 [] {
	     return litmus(
	         "fetch_or, fetch_and",
	         [](std::byte* b, std::byte*, Cells&) -> Threads {
		         std::byte* c = b + 24;
		         return {[=] { M::fetch_or(c, 5, Order::relaxed); },
				         [=] {
			                 M::fetch_or(c, 2, Order::relaxed);
			                 M::fetch_and(c, ~std::uint64_t{2}, Order::relaxed);
		                 }};
	         },
	         [](const Cells&, std::byte* b) { return final_word(b, 3) != 5; });
     },
	 nullptr, true},
    {"rmw.cas-one-winner", E::pass,
	 [] {
	     return litmus(
	         "cas",
	         [](std::byte* b, std::byte*, Cells& c) -> Threads {
		         std::byte* w = b + 24;
		         return {[=, &c] { c.r1 = M::cas(w, 0, 1, Order::relaxed) ? 1 : 0; },
				         [=, &c] { c.r2 = M::cas(w, 0, 2, Order::relaxed) ? 1 : 0; }};
	         },
	         [](const Cells& c, std::byte* b) {
		         return c.r1 + c.r2 != 1 || final_word(b, 3) != (c.r1 ? 1u : 2u);
	         });
     },
	 nullptr, true},
    {"rmw.release-sequence", E::pass,
	 [] {
	     return litmus(
	         "release sequence",
	         [](std::byte* b, std::byte*, Cells& c) -> Threads {
		         std::byte *x = b, *f = b + 16;
		         return {[=] {
			                 M::store(x, 1, Order::relaxed);
			                 M::store(f, 1, Order::release);
		                 },
				         [=] { M::fetch_add(f, 1, Order::relaxed); },
				         [=, &c] {
			                 c.r1 = M::load(f, Order::acquire);
			                 if (c.r1 == 2) {
				                 c.r2 = M::load(x, Order::relaxed);
			                 }
		                 }};
	         },
	         [](const Cells& c, std::byte*) { return c.r1 == 2 && c.r2 == 0; });
     },
	 nullptr, true},
    // C++ allows the readers to disagree (non-multi-copy-atomic); RVWMO forbids it. The model is
    // weaker than the hardware here, as C++ is: false alarms possible, never false passes.
    {"iriw.acquire", E::flaw, [] { return iriw(false); }, "weak outcome"},
    {"iriw.fences", E::pass, [] { return iriw(true); }, nullptr, true},
    {"lb.known-gap", E::gap,
	 [] {
	     // r1 = y; x = 1 || r2 = x; y = 1: r1 = r2 = 1 needs a load to read a store later in
	     // another thread's program order. This model cannot (LLD-02.8 §4.3).
	     return litmus(
	         "LB",
	         [](std::byte* b, std::byte*, Cells& c) -> Threads {
		         std::byte *x = b, *y = b + 8;
		         return {[=, &c] {
			                 c.r1 = M::load(y, Order::relaxed);
			                 M::store(x, 1, Order::relaxed);
		                 },
				         [=, &c] {
			                 c.r2 = M::load(x, Order::relaxed);
			                 M::store(y, 1, Order::relaxed);
		                 }};
	         },
	         [](const Cells& c, std::byte*) { return c.r1 == 1 && c.r2 == 1; });
     }},
    {"r1.writer-rule", E::flaw,
	 [] {
	     auto mem = std::make_unique<Memory>();
	     std::byte* b = mem->words.data();
	     Model m;
	     m.name = "R.1";
	     m.regions.push_back(Region{mem->words, 0, false, "owned-by-T0"});
	     m.threads = {[=] { M::store(b, 1, Order::relaxed); },
		              [=] { M::store(b + 8, 1, Order::relaxed); }};
	     return kaos::check::check(m);
     },
	 "R.1: T1 wrote region 0"},
    {"plain.race", E::flaw, [] { return plain_mp(Order::relaxed); }, "data race"},
    {"plain.release-acquire", E::pass, [] { return plain_mp(Order::release); }, nullptr, true},
    {"wait.stranded", E::flaw,
	 [] {
	     return litmus(
	         "stranded",
	         [](std::byte*, std::byte*, Cells&) -> Threads {
		         return {[] { kaos::check::kernel_wait_above(0, 0); }};
	         },
	         [](const Cells&, std::byte*) { return false; }, {}, false, 1);
     },
	 "stranded"},
    {"wait.deadline-rescue", E::pass,
	 [] {
	     return litmus(
	         "deadline rescue",
	         [](std::byte*, std::byte*, Cells&) -> Threads {
		         return {[] { kaos::check::kernel_wait_above_or_timeout(0, 0); }};
	         },
	         [](const Cells&, std::byte*) { return false; }, {}, false, 1);
     },
	 nullptr, true},
};

} // namespace

int main(int argc, char** argv)
{
	try {
		return kaos::model::run_cases(argc, argv, cases);
	} catch (...) {
		std::fputs("litmus: an exception ended the run\n", stderr);
		return 2;
	}
}
