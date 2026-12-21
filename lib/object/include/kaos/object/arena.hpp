// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Arenas (LLD-02.3 §3.7, §4.1): one per kind, a contiguous range of slots `slot_bytes` apart,
// committed at boot for `capacity` slots and never grown (K.1). Slot 0 is never used, so index
// 0 means "none". A freed slot goes to the back of a FIFO and is reused only after `reuse_delay`
// others of its kind have been freed, or when the never-used slots run out: a stale reference
// meets a slot that has moved on, and generations are spent across the arena, not on one slot.
//
// The descriptor's list fields are under its lock, a leaf. Slot headers are touched through the
// world. A slot taken from the never-used range is given its first state here (generation 1,
// dead): committed frames are zero, and no handle can name an index above the high-water mark.
#pragma once

#include <cstdint>

#include "kaos/object/flaws.hpp"
#include "kaos/object/object.hpp"
#include "kaos/sync/world.hpp"

namespace kaos::object {

using sync::Order;

struct ArenaDesc {
    u8 kind;
    u32 slot_bytes;           // 64 + the kind's body, rounded up to 64
    u32 capacity;             // slots committed, slot 0 included
    u32 hwm = 1;              // the first never-used slot
    u32 free_head = 0, free_tail = 0;
    u32 free_count = 0;
    u32 retired = 0;          // slots retired at kGenMax (§4.1)
    u32 reuse_delay = kReuseDelay;
    u64 base;                 // the address of slot 0
    alignas(64) u64 lock = 0; // a leaf; a World lock word
};

inline ObjectHeader* arena_header(const ArenaDesc& a, u32 index)
{
    return reinterpret_cast<ObjectHeader*>(a.base + u64{index} * a.slot_bytes);
}

constexpr bool valid_slot_bytes(u32 b) { return b >= kHeaderBytes && b % 64 == 0; }

// An index whose slot is free (dead, not on any list), or 0: the arena is exhausted.
template <sync::World W>
u32 arena_take(ArenaDesc& a)
{
    W::lock(&a.lock);
    u32 i = 0;
    bool fresh = false;
    const u32 delay = table_flaws_of<W>().no_reuse_delay ? 0 : a.reuse_delay;
    if (a.free_count > delay || (a.hwm >= a.capacity && a.free_count > 0)) {
        i = a.free_head;                                  // the oldest freed
        ObjectHeader* h = arena_header(a, i);
        a.free_head = u32(W::load(&h->link, Order::relaxed));
        if (a.free_head == 0) a.free_tail = 0;
        a.free_count--;
        W::store(&h->link, 0, Order::relaxed);
    } else if (a.hwm < a.capacity) {
        i = a.hwm++;                                      // never used
        fresh = true;
    }
    W::unlock(&a.lock);
    if (fresh) {
        ObjectHeader* h = arena_header(a, i);
        W::store(&h->state, kFreshState, Order::relaxed);
        W::store(&h->claim, 0, Order::relaxed);
        W::store(&h->kill_claim, 0, Order::relaxed);
    }
    return i;
}

// Returns a slot at the end of its teardown (§4.7). The slot is dead; its pins may still be
// counted by late rejected try_pins, which leave on their own.
template <sync::World W>
void arena_give(ArenaDesc& a, u32 i)
{
    ObjectHeader* h = arena_header(a, i);
    W::lock(&a.lock);
    W::store(&h->link, 0, Order::relaxed);
    if (a.free_tail)
        W::store(&arena_header(a, a.free_tail)->link, i, Order::relaxed);
    else
        a.free_head = i;
    a.free_tail = i;
    a.free_count++;
    W::unlock(&a.lock);
}

// A slot whose death reached kGenMax: never given back, counted for the platform report.
// (The header's `retired` flag is set by finish, in kernel.hpp.)
template <sync::World W>
void arena_retire(ArenaDesc& a)
{
    W::lock(&a.lock);
    a.retired++;
    W::unlock(&a.lock);
}

}  // namespace kaos::object
