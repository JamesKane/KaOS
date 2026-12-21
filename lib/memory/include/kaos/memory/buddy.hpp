// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The frame allocator (LLD-02.4 §3.5, §4.3, §4.4): per-node binary buddy lists in zones, and
// per-core magazines of order-0 frames in front of them.
//
// BUDDY. Knowlton 1965; Knuth TAOCP vol. 1 §2.5. Blocks are aligned in physical frame numbers,
// so the buddy of block p of order k is p ^ (1 << k) and an order-9 block is a 2 MiB page. A
// buddy may merge only if it is RAM (checked before its record is read: a hole's record may be
// unmapped), is the head of a free block of the same order, and is in the same zone. The list
// links live in the free block's first frame (word 0 next, word 1 previous); the record's `link`
// copies `next`. Every list change holds the node lock, a leaf.
//
// MAGAZINES. Two batches of kMagBatch order-0 General frames per core, touched only by their
// core with interrupts masked, so they need no lock. A refill takes the frames' blocks off the
// lists under the node lock and writes the batch after unlocking (Athanor milestone 13); a flush
// takes the lock once for the batch and merges each frame. A frame in a magazine is Free and
// not a head, so no merge can take it.
//
// frames_free counts the frames on the lists and in magazines: refill and flush leave it alone,
// alloc and free change it with one relaxed add.
#pragma once

#include <bit>
#include <cstdint>

#include "kaos/memory/boot_alloc.hpp"
#include "kaos/memory/frame.hpp"

namespace kaos::mem {

// The deliberate breaks the controls build (§8.1), all false in the kernel.
struct BuddyFlaws {
    bool merge_across_zones = false;  // a merge that ignores the zone boundary
    bool flush_drops_last = false;    // a magazine flush that forgets the batch's last frame
};
template <class W>
consteval BuddyFlaws buddy_flaws_of() {
    if constexpr (requires { W::buddy_flaws; })
        return W::buddy_flaws;
    else
        return BuddyFlaws{};
}

inline constexpr u32 kZones = 3;  // the index is the Pool value: General, Low, Contig (P2)

struct FreeArea {
    Pfn head[kMaxOrder + 1];
    u64 count[kMaxOrder + 1];
};
struct Zone {
    FreeArea area;
    Pfn lo, hi;        // [lo, hi) frame numbers
    u64 free_frames;   // on this zone's lists
};
struct Node {
    Zone zone[kZones];
    const RamMap* ram;
    alignas(64) u64 lock;  // a leaf, on its own cache line (Ath-07 §5.2)
    alignas(64) u64 frames_total;
    u64 frames_free;       // relaxed adds; lists and magazines
};

struct Batch {
    u32 count;
    Pfn pfn[kMagBatch];
};
static_assert(sizeof(Batch) == 132);
struct alignas(64) Magazine {
    Batch b[kMagBatches];
};

enum class ZonePref : u8 {
    General,  // General, then Low: memory every device reaches is spent last
    Low,      // Low only (WITHIN_REACH, P2)
};

namespace detail {

template <FrameWorld W>
void push(Node& n, u32 z, Pfn p, u8 k) {
    FreeArea& a = n.zone[z].area;
    Pfn next = a.head[k];
    W::node_store(p, 0, next);
    W::node_store(p, 1, kNoPfn);
    if (next != kNoPfn) W::node_store(next, 1, p);
    set_meta<W>(p, {next, 0, FrameState::Free, pool_byte(Pool(z), k)});
    a.head[k] = p;
    a.count[k]++;
    n.zone[z].free_frames += u64{1} << k;
}

template <FrameWorld W>
void unlink(Node& n, u32 z, Pfn p, u8 k) {
    FreeArea& a = n.zone[z].area;
    Pfn next = Pfn(W::node_load(p, 0)), prev = Pfn(W::node_load(p, 1));
    if (prev != kNoPfn) {
        W::node_store(prev, 0, next);
        Meta pm = meta<W>(prev);
        pm.link = next;
        set_meta<W>(prev, pm);
    } else {
        a.head[k] = next;
    }
    if (next != kNoPfn) W::node_store(next, 1, prev);
    set_meta<W>(p, {kNoPfn, 0, FrameState::Free, pool_byte(Pool(z), kNotHead)});
    a.count[k]--;
    n.zone[z].free_frames -= u64{1} << k;
}

// Puts block p of order k of zone z on the lists, merged with every free buddy. Node lock held.
template <FrameWorld W>
void merge_push(Node& n, u32 z, Pfn p, u8 k) {
    constexpr BuddyFlaws F = buddy_flaws_of<W>();
    while (k < kMaxOrder) {
        Pfn b = p ^ (Pfn{1} << k);
        if (!n.ram->contains(b)) break;
        Meta m = meta<W>(b);
        if (m.state != FrameState::Free || m.order() != k) break;
        if (!F.merge_across_zones && u32(m.pool_of()) != z) break;
        unlink<W>(n, u32(m.pool_of()), b, k);
        if (b < p) p = b;
        k++;
    }
    push<W>(n, z, p, k);
}

// The largest order-k block that starts at p, ends by `end`, and is aligned.
constexpr u8 fit_order(Pfn p, Pfn end) {
    u8 k = u8(std::countr_zero(p));
    if (k > kMaxOrder) k = kMaxOrder;
    while ((u64{1} << k) > u64{end} - p) k--;
    return k;
}

constexpr u32 zone_index(const Node& n, Pfn p) {
    for (u32 z = 0; z < kZones; z++)
        if (p >= n.zone[z].lo && p < n.zone[z].hi) return z;
    return u32(Pool::General);
}

template <FrameWorld W>
void mark_allocated(Pfn p, u64 frames, u32 z) {
    for (u64 i = 0; i < frames; i++) {
        set_meta<W>(Pfn(p + i), {kNoPfn, 0, FrameState::Allocated, pool_byte(Pool(z), kNotHead)});
        set_counts<W>(Pfn(p + i), 0, 1);
    }
}

}  // namespace detail

// The zones (§4.4): Low is RAM below `low_limit` (frame number of the lowest device reach limit;
// kNoPfn if every device reaches all RAM), General the rest. Contig is empty until P2.
inline void node_init(Node& n, const RamMap& ram, Pfn low_limit) {
    n = Node{};
    n.ram = &ram;
    Pfn split = ram.first();
    if (low_limit != kNoPfn) split = low_limit < ram.first() ? ram.first() : low_limit > ram.end() ? ram.end() : low_limit;
    n.zone[u32(Pool::Low)].lo = ram.first();
    n.zone[u32(Pool::Low)].hi = split;
    n.zone[u32(Pool::General)].lo = split;
    n.zone[u32(Pool::General)].hi = ram.end();
}

// Frees [lo, hi) of RAM into its zones, in the largest aligned blocks that fit (§4.1 step 3).
template <FrameWorld W>
void free_range(Node& n, Pfn lo, Pfn hi) {
    for (u32 z = 0; z < kZones; z++) {
        Pfn a = lo > n.zone[z].lo ? lo : n.zone[z].lo;
        Pfn b = hi < n.zone[z].hi ? hi : n.zone[z].hi;
        if (a >= b) continue;
        for (Pfn p = a; p < b; p++) {
            set_meta<W>(p, {kNoPfn, 0, FrameState::Free, pool_byte(Pool(z), kNotHead)});
            set_counts<W>(p, 0, 0);
        }
        W::lock(&n.lock);
        for (Pfn p = a; p < b;) {
            u8 k = detail::fit_order(p, b);
            detail::merge_push<W>(n, z, p, k);
            p += Pfn{1} << k;
        }
        W::unlock(&n.lock);
        W::fetch_add(&n.frames_free, u64{b} - a, Order::relaxed);
    }
}

// One block of 2^order frames, each Allocated with one holding unit (§4.2). kNoPfn if none.
template <FrameWorld W>
Pfn alloc_block(Node& n, u8 order, ZonePref pref = ZonePref::General, bool zero = false) {
    if (order > kMaxOrder) return kNoPfn;
    const u32 general[] = {u32(Pool::General), u32(Pool::Low)};
    const u32 low[] = {u32(Pool::Low)};
    const u32* zs = pref == ZonePref::General ? general : low;
    const u32 nz = pref == ZonePref::General ? 2 : 1;
    Pfn p = kNoPfn;
    u32 z = 0;
    W::lock(&n.lock);
    for (u32 i = 0; i < nz && p == kNoPfn; i++) {
        z = zs[i];
        FreeArea& a = n.zone[z].area;
        for (u8 j = order; j <= kMaxOrder; j++) {
            if (a.count[j] == 0) continue;
            p = a.head[j];
            detail::unlink<W>(n, z, p, j);
            while (j > order) {  // split: hand out the low half
                j--;
                detail::push<W>(n, z, Pfn(p + (Pfn{1} << j)), j);
            }
            break;
        }
    }
    W::unlock(&n.lock);
    if (p == kNoPfn) return kNoPfn;
    const u64 frames = u64{1} << order;
    detail::mark_allocated<W>(p, frames, z);
    W::fetch_add(&n.frames_free, ~(frames - 1), Order::relaxed);  // - frames
    if (zero)
        for (u64 i = 0; i < frames; i++) W::zero_frame(Pfn(p + i));
    return p;
}

// Returns a block alloc_block gave (or one Allocated frame, order 0) to its zone's lists.
template <FrameWorld W>
void free_block(Node& n, Pfn p, u8 order) {
    const u32 z = u32(meta<W>(p).pool_of());
    const u64 frames = u64{1} << order;
    for (u64 i = 0; i < frames; i++) {
        set_meta<W>(Pfn(p + i), {kNoPfn, 0, FrameState::Free, pool_byte(Pool(z), kNotHead)});
        set_counts<W>(Pfn(p + i), 0, 0);
    }
    W::lock(&n.lock);
    detail::merge_push<W>(n, z, p, order);
    W::unlock(&n.lock);
    W::fetch_add(&n.frames_free, frames, Order::relaxed);
}

// ---- Magazines -------------------------------------------------------------------------------

// Fills an empty batch with up to kMagBatch General frames; 0 if General has none.
template <FrameWorld W>
u32 refill(Node& n, Batch& b) {
    struct Taken {
        Pfn p;
        u8 k;
    } got[kMagBatch];
    u32 ng = 0, need = kMagBatch;
    constexpr u32 z = u32(Pool::General);
    FreeArea& a = n.zone[z].area;
    W::lock(&n.lock);
    while (need > 0) {
        u8 t = u8(std::bit_width(need) - 1);  // the largest order that still fits
        int j = -1;
        for (u8 i = t; i <= kMaxOrder; i++)
            if (a.count[i]) { j = i; break; }
        if (j >= 0) {
            Pfn p = a.head[j];
            detail::unlink<W>(n, z, p, u8(j));
            while (j > t) {
                j--;
                detail::push<W>(n, z, Pfn(p + (Pfn{1} << j)), u8(j));
            }
            got[ng++] = {p, t};
        } else {
            for (int i = t - 1; i >= 0 && j < 0; i--)
                if (a.count[i]) j = i;
            if (j < 0) break;
            Pfn p = a.head[j];
            detail::unlink<W>(n, z, p, u8(j));
            got[ng++] = {p, u8(j)};
        }
        need -= u32{1} << got[ng - 1].k;
    }
    W::unlock(&n.lock);
    // Outside the lock: the blocks are this core's now.
    b.count = 0;
    for (u32 i = 0; i < ng; i++)
        for (u32 f = 0; f < (u32{1} << got[i].k); f++) b.pfn[b.count++] = got[i].p + f;
    return b.count;
}

// Returns a batch to the lists, merging each frame, under one hold of the node lock.
template <FrameWorld W>
void flush(Node& n, Batch& b) {
    constexpr BuddyFlaws F = buddy_flaws_of<W>();
    const u32 count = F.flush_drops_last && b.count ? b.count - 1 : b.count;
    W::lock(&n.lock);
    for (u32 i = 0; i < count; i++) detail::merge_push<W>(n, u32(Pool::General), b.pfn[i], 0);
    W::unlock(&n.lock);
    b.count = 0;
}

// An order-0 frame for this core (§4.3), Allocated with one unit; zeroed if asked. From the
// magazine when General has frames, else straight from Low. kNoPfn: none left.
template <FrameWorld W>
Pfn alloc0(Node& n, Magazine& m, bool zero = false) {
    if (m.b[0].count == 0) {
        if (m.b[1].count > 0) {
            Batch t = m.b[0];
            m.b[0] = m.b[1];
            m.b[1] = t;
        } else if (refill<W>(n, m.b[0]) == 0) {
            return alloc_block<W>(n, 0, ZonePref::General, zero);
        }
    }
    Pfn p = m.b[0].pfn[--m.b[0].count];
    detail::mark_allocated<W>(p, 1, u32(Pool::General));
    W::fetch_add(&n.frames_free, ~u64{0}, Order::relaxed);  // - 1
    if (zero) W::zero_frame(p);
    return p;
}

template <FrameWorld W>
void free0(Node& n, Magazine& m, Pfn p) {
    if (meta<W>(p).pool_of() != Pool::General) return free_block<W>(n, p, 0);
    set_meta<W>(p, {kNoPfn, 0, FrameState::Free, pool_byte(Pool::General, kNotHead)});
    set_counts<W>(p, 0, 0);
    if (m.b[0].count == kMagBatch) {
        if (m.b[1].count == kMagBatch) flush<W>(n, m.b[1]);
        Batch t = m.b[0];
        m.b[0] = m.b[1];
        m.b[1] = t;
    }
    m.b[0].pfn[m.b[0].count++] = p;
    W::fetch_add(&n.frames_free, 1, Order::relaxed);
}

// ---- The audit -------------------------------------------------------------------------------

// Walks every list under the node lock: each head is Free, of the list's order and zone, wholly
// inside its zone and in RAM, linked both ways; the counts and free_frames agree. For tests and,
// later, the stuck report.
struct Audit {
    const char* fault;  // nullptr: consistent
    Pfn at;
    u64 list_frames;
};
template <FrameWorld W>
Audit audit(Node& n) {
    Audit r{nullptr, kNoPfn, 0};
    W::lock(&n.lock);
    for (u32 z = 0; z < kZones && !r.fault; z++) {
        u64 zone_frames = 0;
        for (u8 k = 0; k <= kMaxOrder && !r.fault; k++) {
            u64 count = 0;
            Pfn prev = kNoPfn;
            for (Pfn p = n.zone[z].area.head[k]; p != kNoPfn && !r.fault; p = Pfn(W::node_load(p, 0))) {
                const Pfn end = Pfn(p + (Pfn{1} << k));
                if (!n.ram->contains(p) || !n.ram->contains(end - 1)) {
                    r = {"a free block outside RAM", p, 0};
                    break;
                }
                const Meta m = meta<W>(p);
                if (p < n.zone[z].lo || end > n.zone[z].hi)
                    r = {"a free block outside its zone", p, 0};
                else if (p & ((Pfn{1} << k) - 1))
                    r = {"a free block not aligned to its order", p, 0};
                else if (m.state != FrameState::Free || m.order() != k || u32(m.pool_of()) != z)
                    r = {"a list head whose record disagrees", p, 0};
                else if (Pfn(W::node_load(p, 1)) != prev)
                    r = {"a broken back link", p, 0};
                else if (++count > n.zone[z].area.count[k])
                    r = {"a list longer than its count", p, 0};
                prev = p;
            }
            if (!r.fault && count != n.zone[z].area.count[k]) r = {"a list shorter than its count", prev, 0};
            zone_frames += count << k;
        }
        if (!r.fault && zone_frames != n.zone[z].free_frames) r = {"a zone's free_frames is wrong", kNoPfn, 0};
        r.list_frames += zone_frames;
    }
    W::unlock(&n.lock);
    return r;
}

}  // namespace kaos::mem
