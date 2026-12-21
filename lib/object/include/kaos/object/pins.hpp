// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Pins and the two-part destroy (Ath-01 §3, K.47; LLD-02.3 §3.1, §4.2), for one slot: Athanor's
// lib/object `CountedSlot` with `SoundPins`, ported line for line. try_pin is one optimistic
// AMO, no lock. Destroy first moves the generation on and stops new pins; part 2 runs once per
// death, from the LAST unpin or from destroy itself if no pin is held; part 2 drains the wait
// queue, lets the object release what it holds (`scrub`), poisons the contents and frees the slot.
//
// ONE STATE WORD, found by Athanor's S2: [ generation | dead | pins ]. Destroy sets dead and
// bumps the generation in ONE add; try_pin counts and reads both in ONE add; part 2 is claimed
// with the dead incarnation's generation as a tag that create never resets, by an atomic MAX
// (a stale unpinner's older tag loses to a newer death). The broken designs stay as flaws.
//
// MEMORY ORDERS (Ath-09 Q14). try_pin: acquire (the contents were written before the release
// that made the object live); unpin and destroy: acq_rel (the last unpin sees every reader's
// work before part 2 scrubs); create: release (it publishes the new contents). Under an object
// lock (the spike's LockedSlot) the lock orders everything and the words are relaxed. The
// checker shows the first and last and CANNOT show unpin's release is needed (load buffering,
// LLD-02.8 §4.3). Keep it.
//
// [KaOS] This is the spike's slot (contents stand for the object's memory); LLD-02.3's
// ObjectHeader carries the same state word and these functions at M4.
#pragma once

#include <cstdint>
#include <type_traits>

#include "kaos/object/flaws.hpp"
#include "kaos/sync/world.hpp"

namespace kaos::object {

using sync::Order;
using u64 = std::uint64_t;

struct Slot {
    u64 state;    // generation | dead | pins
    u64 data;     // the object's contents (stands for its memory)
    u64 free;     // 1: the slot may be reused
    u64 claim;    // the generation whose part 2 has been taken
    u64 waiters;  // threads queued on the object
    u64 lock;     // the spike's LockedSlot object lock
    u64 pad[2];
};
static_assert(sizeof(Slot) == 64);
// The part 2 claim is an unsigned 64-bit fetch_max, so RV64 uses amomaxu.d and tags need not
// stay below 2^63 (LLD-01.3 §4.2). A signed claim would compile to amomax.d.
static_assert(std::is_same_v<decltype(Slot::claim), std::uint64_t>);

inline constexpr u64 kPoison = 0xdead;
// Doorbells part 2 rings.
inline constexpr unsigned kWakeWaiters = 0;
inline constexpr unsigned kSlotFree = 1;

enum class PinResult : std::uint8_t { pinned, gone, limit };

namespace detail {

constexpr Order ord(Order o, bool locked) { return locked ? Order::relaxed : o; }

template <sync::World W>
void drain(Slot& s) {
    if (W::load(&s.waiters, Order::relaxed) > 0) W::signal(kWakeWaiters);
}

template <sync::World W>
void scrub(Slot& s) {
    if constexpr (requires { W::scrub(&s); }) W::scrub(&s);
}

// Part 2 of destroy: no pin remains. Taken once per death, by tag.
template <sync::World W>
void reclaim(Slot& s, u64 tag, bool locked) {
    constexpr PinFlaws F = pin_flaws_of<W>();
    if constexpr (F.plain_claim_flag) {
        if (W::exchange(&s.claim, 1, ord(Order::acq_rel, locked)) != 0) return;
    } else if constexpr (F.equality_claim) {
        if (W::exchange(&s.claim, tag, ord(Order::acq_rel, locked)) == tag) return;
    } else {
        // Monotonic: a death's tag is above every earlier one, so the claim is won iff it was
        // below this tag. A stale unpinner's older tag finds a higher claim and loses.
        if (W::fetch_max(&s.claim, tag, ord(Order::acq_rel, locked)) >= tag) return;
    }
    if constexpr (!F.drain_in_part1) drain<W>(s);
    if constexpr (!F.scrub_in_part1) scrub<W>(s);
    W::store(&s.data, kPoison, Order::relaxed);
    // D8: a slot whose generation reached its maximum is RETIRED: never marked free, so never
    // reused and never wrapped.
    if (!F.never_retire && tag >= F.generation_max) return;
    W::store(&s.free, 1, ord(Order::release, locked));
    W::signal(kSlotFree);
}

template <sync::World W>
void unpin(Slot& s, bool locked) {
    constexpr PinFlaws F = pin_flaws_of<W>();
    u64 old = W::fetch_add(&s.state, ~u64{0}, ord(Order::acq_rel, locked));  // -1
    if ((old & F.dead()) != 0 && (old & F.pin_mask()) == 1 && !F.skip_part2_on_last_unpin)
        reclaim<W>(s, F.generation(old), locked);
}

template <sync::World W>
void destroy(Slot& s, bool locked) {
    constexpr PinFlaws F = pin_flaws_of<W>();
    // Part 1, one atomic step: the generation moves on and new pins stop.
    u64 old = W::fetch_add(&s.state, F.dead() + F.gen_one(), ord(Order::acq_rel, locked));
    if constexpr (F.drain_in_part1) drain<W>(s);
    if constexpr (F.scrub_in_part1) scrub<W>(s);
    if ((old & F.pin_mask()) == 0 || F.free_ignoring_pins) reclaim<W>(s, F.generation(old) + 1, locked);
}

template <sync::World W>
u64 create(Slot& s, u64 data, bool locked) {
    constexpr PinFlaws F = pin_flaws_of<W>();
    W::store(&s.data, data, Order::relaxed);
    // Clear the dead mark by adding its negation, leaving any pin a late, rejected try_pin has
    // counted for itself. A release: it publishes the contents above. The generation stays:
    // destroy moved it on, so every handle to the old object is already stale.
    u64 old = W::fetch_add(&s.state, u64{0} - F.dead(), ord(Order::release, locked));
    if constexpr (F.plain_claim_flag) W::store(&s.claim, 0, Order::relaxed);
    W::store(&s.free, 0, Order::relaxed);
    return F.generation(old);
}

}  // namespace detail

// Takes a pin on the object named by `gen`: pinned, gone (Revoked) or limit (Limit).
template <sync::World W>
PinResult try_pin(Slot& s, u64 gen) {
    constexpr PinFlaws F = pin_flaws_of<W>();
    if constexpr (F.check_then_count) {
        u64 seen = W::load(&s.state, Order::acquire);
        if (F.generation(seen) != gen || (seen & F.dead()) != 0) return PinResult::gone;
        W::fetch_add(&s.state, 1, Order::acquire);
        return PinResult::pinned;
    }
    // Count first, and read what was there in the same step: a pin that finds the object dead,
    // or another generation (the slot was reused), gives itself back.
    u64 old = W::fetch_add(&s.state, 1, Order::acquire);
    // D8: guarded in release builds too. A carry out of the field would set dead, and another
    // core's unpin would then run part 2 on a live object. Refuse and give the count back; the
    // headroom covers the pins other cores have added and not yet undone.
    if (!F.no_pin_guard && (old & F.pin_mask()) >= F.pin_limit()) {
        detail::unpin<W>(s, false);
        return PinResult::limit;
    }
    if ((old & F.dead()) == 0 && F.generation(old) == gen) return PinResult::pinned;
    detail::unpin<W>(s, false);
    return PinResult::gone;
}

template <sync::World W>
void unpin(Slot& s) {
    detail::unpin<W>(s, false);
}

template <sync::World W>
void destroy(Slot& s) {
    detail::destroy<W>(s, false);
}

// Makes the freed slot live again; returns the new object's generation.
template <sync::World W>
u64 create(Slot& s, u64 data) {
    return detail::create<W>(s, data, false);
}

}  // namespace kaos::object
