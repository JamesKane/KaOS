// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// lib/ring (LLD-02.9 §4.10): Athanor's ring (Ath-02 §2-3, S1-checked, written from that text),
// ported line for line to C++ templates over a RingWorld. A layout and a protocol over two
// regions; the kernel never interprets it.
//
// Rules: R.3 read the peer's header once, into locals, and check it; R.5 slots before cursor
// (release), cursor before slots (acquire); R.6 store my threshold, full fence, re-check the
// peer's cursor (and the mirror image in `advance`); R.7 a batching waiter (k > 1) sleeps with a
// deadline; R.8 a cursor that runs past what fits closes the ring for good.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include "kaos/abi/ring.h"
#include "kaos/sync/world.hpp"

namespace kaos::ring {

using sync::Order;
using u64 = std::uint64_t;

// Deliberate flaws (LLD-02.8 §4.8), off in every world but a checker's.
struct RingFlaws {
    bool no_recheck = false;      // prepare_wait sleeps without re-reading the peer's cursor
    bool no_bound_check = false;  // trust a peer cursor that runs past what fits (R.8)
};

template <class W>
consteval RingFlaws ring_flaws_of() {
    if constexpr (requires { W::ring_flaws; })
        return W::ring_flaws;
    else
        return RingFlaws{};
}

enum class Wait { go, sleep };

namespace layout {
inline constexpr std::size_t header = KAOS_RING_OFF_HEADER;
inline constexpr std::size_t tail = KAOS_RING_OFF_TAIL;
inline constexpr std::size_t producer_wake = KAOS_RING_OFF_PWAKE;
inline constexpr std::size_t head = KAOS_RING_OFF_HEAD;
inline constexpr std::size_t consumer_wake = KAOS_RING_OFF_CWAKE;
inline constexpr std::size_t slots = KAOS_RING_OFF_SLOTS;
inline constexpr u64 never = KAOS_RING_NEVER;
inline constexpr u64 magic = KAOS_RING_MAGIC;
inline constexpr u64 version = KAOS_RING_VERSION;

// Bytes a producer region of `count` slots of `slot_size` takes; nullopt if invalid.
constexpr std::optional<std::size_t> size(std::size_t slot_size, std::size_t count) {
    if (slot_size == 0 || slot_size % 8 != 0 || slot_size > KAOS_RING_MAX_SLOT) return std::nullopt;
    if (count == 0 || count > KAOS_RING_MAX_SLOTS || (count & (count - 1)) != 0) return std::nullopt;
    return slots + slot_size * count;
}
}  // namespace layout

// R.5 to R.7, written once for both sides.
template <sync::RingWorld W>
struct Sync {
    static constexpr RingFlaws flaws = ring_flaws_of<W>();

    // Moves a cursor I own by n. True if this step crossed the peer's threshold, so its doorbell
    // must be rung.
    static bool advance(std::byte* cursor, const std::byte* peer_wake, u64 old, u64 n) {
        // Release: the slots (or, for a consumer, its slot copies) are done before the cursor is
        // seen. Pairs with the peer's acquire load of the cursor (R.5).
        W::store(cursor, old + n, Order::release);
        // Full fence: pairs with the fence in prepare_wait (R.6).
        W::fence(Order::seq_cst);
        // Relaxed: the fence orders it; the threshold only decides whether to ring.
        u64 w = W::load(peer_wake, Order::relaxed);
        return old < w && w <= old + n;
    }

    // About to sleep until the peer's cursor reaches `target`.
    static Wait prepare_wait(std::byte* wake, const std::byte* peer_cursor, u64 target) {
        // Relaxed store, full fence, re-check (R.6): either this side sees the peer's new cursor,
        // or the peer's `advance` sees this threshold.
        W::store(wake, target, Order::relaxed);
        W::fence(Order::seq_cst);
        // Acquire: if we go on to read slots, their bytes arrive with the cursor.
        if (!flaws.no_recheck && W::load(peer_cursor, Order::acquire) >= target) {
            W::store(wake, layout::never, Order::relaxed);
            return Wait::go;
        }
        return Wait::sleep;
    }

    static void end_wait(std::byte* wake) { W::store(wake, layout::never, Order::relaxed); }

    // R.3: read the producer region's header once, into locals, and check it against what this
    // side expects. The slot count, or nullopt.
    static std::optional<u64> attach(const std::byte* producer, std::size_t producer_size, std::size_t consumer_size,
                                     std::size_t slot_size, u64 format) {
        if (consumer_size < layout::slots) return std::nullopt;
        u64 w0 = W::load(producer + layout::header, Order::relaxed);       // magic, version
        u64 w1 = W::load(producer + layout::header + 8, Order::relaxed);   // features, slot size
        u64 w2 = W::load(producer + layout::header + 16, Order::relaxed);  // slot count
        u64 w3 = W::load(producer + layout::header + 24, Order::relaxed);  // format
        u64 their_slot_size = w1 >> 32;
        if (w0 != (layout::magic | layout::version << 32)) return std::nullopt;
        if ((w1 & 0xFFFF'FFFF) != 0) return std::nullopt;  // an unknown required feature refuses the ring
        if (w2 >> 32 != 0 || w3 != format || their_slot_size != slot_size) return std::nullopt;
        auto need = layout::size(slot_size, static_cast<std::size_t>(w2));
        if (!need || *need > producer_size) return std::nullopt;
        return w2;
    }

    // Writes a producer region's header and its threshold (NEVER), before it is sealed.
    static bool format_producer(std::byte* region, std::size_t size, std::size_t slot_size, std::size_t count,
                                u64 format) {
        auto need = layout::size(slot_size, count);
        if (!need || *need > size) return false;
        W::store(region + layout::header, layout::magic | layout::version << 32, Order::relaxed);
        W::store(region + layout::header + 8, u64{slot_size} << 32, Order::relaxed);
        W::store(region + layout::header + 16, u64{count}, Order::relaxed);
        W::store(region + layout::header + 24, format, Order::relaxed);
        W::store(region + layout::producer_wake, layout::never, Order::relaxed);
        return true;
    }

    static bool format_consumer(std::byte* region, std::size_t size) {
        if (size < layout::slots) return false;
        W::store(region + layout::consumer_wake, layout::never, Order::relaxed);
        return true;
    }
};

// The producing side of one ring: writes slots and tail, reads head.
template <sync::RingWorld W>
class Producer {
public:
    static bool format(std::byte* region, std::size_t size, std::size_t slot_size, std::size_t count, u64 format) {
        return Sync<W>::format_producer(region, size, slot_size, count, format);
    }

    // Attaches to the ring whose producer region is `mine` and consumer region is `peer`, both
    // mapped for the sizes given. The peer may be hostile.
    static std::optional<Producer> attach(std::byte* mine, std::size_t mine_size, const std::byte* peer,
                                          std::size_t peer_size, std::size_t slot_size, u64 format) {
        auto count = Sync<W>::attach(mine, mine_size, peer_size, slot_size, format);
        if (!count) return std::nullopt;
        Producer p;
        p.pbase_ = mine;
        p.cbase_ = peer;
        p.slot_size_ = slot_size;
        p.slot_count_ = *count;
        p.mask_ = *count - 1;
        p.tail_ = W::load(mine + layout::tail, Order::relaxed);
        p.head_ = W::load(peer + layout::head, Order::acquire);
        return p;
    }

    // How many slots are free to fill (0: full, or broken).
    u64 space() {
        if (broken_) return 0;
        // Acquire: the consumer's copies of the slots it freed are done (R.5).
        head_ = W::load(cbase_ + layout::head, Order::acquire);
        u64 used = tail_ - head_;
        if (!Sync<W>::flaws.no_bound_check && used > slot_count_) {  // head ran past tail: R.8
            broken_ = true;
            return 0;
        }
        return slot_count_ - used;
    }

    // Fills the i-th free slot (i < space()) from `source`. Invisible until `publish`.
    void put(u64 i, const void* source) {
        W::copy(pbase_ + layout::slots + ((tail_ + i) & mask_) * slot_size_, source, slot_size_);
    }

    // Publishes the next n slots (n <= space()). True if the consumer's threshold was crossed
    // and its doorbell must be rung.
    bool publish(u64 n) {
        u64 old = tail_;
        tail_ += n;
        return Sync<W>::advance(pbase_ + layout::tail, cbase_ + layout::consumer_wake, old, n);
    }

    // About to sleep until k slots are free (1 <= k <= slot_count).
    Wait prepare_wait(u64 k) {
        KAOS_WORLD_ASSERT(W, k >= 1 && k <= slot_count_);
        // target = tail + k - count would be negative: there is room already.
        if (tail_ + k <= slot_count_) return Wait::go;
        return Sync<W>::prepare_wait(pbase_ + layout::producer_wake, cbase_ + layout::head, tail_ + k - slot_count_);
    }

    // Awake again: withdraw the threshold.
    void end_wait() { Sync<W>::end_wait(pbase_ + layout::producer_wake); }

    bool broken() const { return broken_; }
    u64 slot_count() const { return slot_count_; }

private:
    Producer() = default;
    std::byte* pbase_ = nullptr;
    const std::byte* cbase_ = nullptr;
    std::size_t slot_size_ = 0;
    u64 slot_count_ = 0;
    u64 mask_ = 0;
    u64 tail_ = 0;
    u64 head_ = 0;
    bool broken_ = false;  // the consumer broke the protocol (R.8): every call fails from here on
};

// The consuming side of one ring: reads slots and tail, writes head.
template <sync::RingWorld W>
class Consumer {
public:
    static bool format(std::byte* region, std::size_t size) { return Sync<W>::format_consumer(region, size); }

    // `mine` is the consumer region, `peer` the producer region.
    static std::optional<Consumer> attach(std::byte* mine, std::size_t mine_size, const std::byte* peer,
                                          std::size_t peer_size, std::size_t slot_size, u64 format) {
        auto count = Sync<W>::attach(peer, peer_size, mine_size, slot_size, format);
        if (!count) return std::nullopt;
        Consumer c;
        c.pbase_ = peer;
        c.cbase_ = mine;
        c.slot_size_ = slot_size;
        c.slot_count_ = *count;
        c.mask_ = *count - 1;
        c.head_ = W::load(mine + layout::head, Order::relaxed);
        c.tail_ = W::load(peer + layout::tail, Order::acquire);
        return c;
    }

    // How many entries are ready (0: empty, or broken).
    u64 ready() {
        if (broken_) return 0;
        // Acquire: the slots the producer published are visible (R.5).
        tail_ = W::load(pbase_ + layout::tail, Order::acquire);
        u64 n = tail_ - head_;
        if (!Sync<W>::flaws.no_bound_check && n > slot_count_) {  // tail ran ahead of what fits: R.8
            broken_ = true;
            return 0;
        }
        return n;
    }

    // Copies the i-th ready entry (i < ready()) out to `destination`, once (R.8).
    void get(u64 i, void* destination) const {
        W::copy(destination, pbase_ + layout::slots + ((head_ + i) & mask_) * slot_size_, slot_size_);
    }

    // Frees the next n entries (n <= ready()). True if the producer's threshold was crossed and
    // its doorbell must be rung.
    bool release(u64 n) {
        u64 old = head_;
        head_ += n;
        return Sync<W>::advance(cbase_ + layout::head, pbase_ + layout::producer_wake, old, n);
    }

    // About to sleep until k entries are ready (1 <= k <= slot_count). k > 1 batches (R.7):
    // such a waiter MUST sleep with a deadline.
    Wait prepare_wait(u64 k) {
        KAOS_WORLD_ASSERT(W, k >= 1 && k <= slot_count_);
        return Sync<W>::prepare_wait(cbase_ + layout::consumer_wake, pbase_ + layout::tail, head_ + k);
    }

    void end_wait() { Sync<W>::end_wait(cbase_ + layout::consumer_wake); }

    bool broken() const { return broken_; }
    u64 slot_count() const { return slot_count_; }

private:
    Consumer() = default;
    const std::byte* pbase_ = nullptr;
    std::byte* cbase_ = nullptr;
    std::size_t slot_size_ = 0;
    u64 slot_count_ = 0;
    u64 mask_ = 0;
    u64 head_ = 0;
    u64 tail_ = 0;
    bool broken_ = false;
};

}  // namespace kaos::ring
