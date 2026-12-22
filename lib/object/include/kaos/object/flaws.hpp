// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Deliberate flaws in the pin code (LLD-02.8 §4.8 kind 2), compiled in through the world: a
// world that defines `static constexpr PinFlaws pin_flaws` gets them, every other world (the
// kernel's, the host's) gets the defaults, so each flawed branch is discarded at compile time.
// The shape fields (pin_bits, pin_headroom, generation_max) let a model narrow the state word so
// that D8's limits are reachable.
#pragma once

#include <cstdint>

namespace kaos::object {

struct PinFlaws {
	bool check_then_count = false;         // try_pin checks, then counts (S2 flaw 1)
	bool free_ignoring_pins = false;       // destroy runs part 2 at once, whatever the pins
	bool drain_in_part1 = false;           // the wait queue is drained by part 1, not part 2
	bool scrub_in_part1 = false;           // the object's own part 2 (scrub) runs at destroy
	bool skip_part2_on_last_unpin = false; // the last unpin of a dead object forgets part 2: a leak
	bool plain_claim_flag = false;         // the first design's claim (S2 finding 1)
	bool equality_claim = false;           // the first fix's exchange-and-compare (S2 finding 2)
	bool no_pin_guard = false;             // D8: a pin is counted whatever the count
	bool never_retire = false;             // D8: a slot at the maximum generation is reused
	// Shape.
	std::uint64_t pin_bits = 16;
	std::uint64_t pin_headroom = 1025; // the kernel computes 2 x cores + 1 at boot (LLD-02.3)
	std::uint64_t generation_max = (std::uint64_t{1} << 47) - 1;

	constexpr std::uint64_t dead() const { return std::uint64_t{1} << pin_bits; }
	constexpr std::uint64_t gen_one() const { return std::uint64_t{1} << (pin_bits + 1); }
	constexpr std::uint64_t pin_mask() const { return dead() - 1; }
	constexpr std::uint64_t pin_limit() const
	{
		return pin_mask() - pin_headroom;
	} // refused at this many
	constexpr std::uint64_t generation(std::uint64_t state) const
	{
		return state >> (pin_bits + 1);
	}
};

template <class W> consteval PinFlaws pin_flaws_of()
{
	if constexpr (requires { W::pin_flaws; }) {
		return W::pin_flaws;
	} else {
		return PinFlaws{};
	}
}

// Deliberate flaws in the table and arenas (LLD-02.3 §8.2 O-7, and §8.1's controls), read
// from the world the same way.
struct TableFlaws {
	bool lookup_no_reread = false;       // O-7: resolve trusts w1/w2 without re-reading w0
	bool install_w0_first = false;       // O-7: install publishes w0 before w1/w2
	bool close_keeps_generation = false; // close empties the slot without moving its generation on
	bool no_reuse_delay = false;         // an arena hands a freed slot straight back
};

// Deliberate flaws in references, destroy and the capability operations (LLD-02.3 §8.2 O-5,
// O-6, O-8, O-9, O-10), read from the world the same way.
struct LifeFlaws {
	bool add_ref_revives = false;      // O-5: add_ref takes a count from 0 (a dying object lives)
	bool release_ref_relaxed = false;  // O-5: release_ref without acquire-release
	bool no_kill_claim = false;        // O-6: every destroyer adds dead + one generation
	bool equality_kill_claim = false;  // O-6: part 1 claimed by exchange-and-compare
	bool kill_claim_after_add = false; // O-6: part 1 claimed after the state add
	bool close_releases_unpinned = false; // O-8: close releases the reference without a pin
	bool side_read_apart = false; // a side count is lowered, then read to see whether it is 0
	bool side_kept_on_attenuate = false; // O-9: attenuate drops a counted right, keeps its count
	bool help_leaves_queued = false; // O-10: the helper works on an object the queue still holds
	bool pushed_twice = false;       // O-10: a torn object is queued twice
	bool owner_unheld = false;       // O-12: an object has no reference on its owner
};

template <class W> consteval LifeFlaws life_flaws_of()
{
	if constexpr (requires { W::life_flaws; }) {
		return W::life_flaws;
	} else {
		return LifeFlaws{};
	}
}

template <class W> consteval TableFlaws table_flaws_of()
{
	if constexpr (requires { W::table_flaws; }) {
		return W::table_flaws;
	} else {
		return TableFlaws{};
	}
}

} // namespace kaos::object
