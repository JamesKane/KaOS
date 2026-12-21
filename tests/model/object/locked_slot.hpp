// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The spike's second variant (Athanor lib/object `LockedSlot`): the single object lock
// (Ath-07 §5.2), pins counted under it. LLD-02.3 does not carry it into the kernel (S4 settled
// on split locks); S2 keeps it because its flaws show that the pin must be counted even under
// a lock.
#pragma once

#include "kaos/object/pins.hpp"

namespace kaos::model {

using object::PinResult;
using object::Slot;
using object::u64;
using sync::Order;

// Uncounted: the deliberate flaw "the lock is the pin, kept past the unlock".
template <sync::World W, bool Uncounted = false>
struct Locked {
    static PinResult try_pin(Slot& s, u64 gen) {
        constexpr object::PinFlaws F = object::pin_flaws_of<W>();
        W::lock(&s.lock);
        u64 seen = W::load(&s.state, Order::relaxed);
        PinResult r = PinResult::pinned;
        if (F.generation(seen) != gen || (seen & F.dead()) != 0)
            r = PinResult::gone;
        else if (!F.no_pin_guard && (seen & F.pin_mask()) >= F.pin_limit())
            r = PinResult::limit;  // under the lock nothing is in flight
        else if (!Uncounted)
            W::fetch_add(&s.state, 1, Order::relaxed);
        W::unlock(&s.lock);
        return r;
    }
    static void unpin(Slot& s) {
        W::lock(&s.lock);
        if (!Uncounted) object::detail::unpin<W>(s, true);
        W::unlock(&s.lock);
    }
    static void destroy(Slot& s) {
        W::lock(&s.lock);
        object::detail::destroy<W>(s, true);
        W::unlock(&s.lock);
    }
    static u64 create(Slot& s, u64 data) {
        W::lock(&s.lock);
        u64 g = object::detail::create<W>(s, data, true);
        W::unlock(&s.lock);
        return g;
    }
};

// The reference version, in the same shape.
template <sync::World W>
struct Counted {
    static PinResult try_pin(Slot& s, u64 gen) { return object::try_pin<W>(s, gen); }
    static void unpin(Slot& s) { object::unpin<W>(s); }
    static void destroy(Slot& s) { object::destroy<W>(s); }
    static u64 create(Slot& s, u64 data) { return object::create<W>(s, data); }
};

}  // namespace kaos::model
