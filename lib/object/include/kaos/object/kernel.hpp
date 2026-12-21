// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Pins, references, the two-part destroy and the capability operations over the object header
// (LLD-02.3 §4.2-§4.9, §5.2): the half of LLD-02.3 that needs a pin, composed from the table
// halves in handle_table.hpp and the arenas in arena.hpp.
//
// PINS are Athanor's CountedSlot (pins.hpp's spike, ported to the header): try_pin counts and
// reads in one acquire AMO and gives the count back if the object is dead, of another generation,
// or at the pin limit. REFERENCES (`refs`) are per incarnation: anything long-lived that names
// it. Zero is terminal, so a dying object is never revived; the last release_ref starts part 1.
// DESTROY PART 1 is claimed per incarnation by an atomic MAX on `kill_claim`, since the last
// release, an explicit DESTROY and a reaper may start one death at once; it sets dead and moves
// the generation on in one add. PART 2 runs once no pin remains (from destroy, or the last
// unpin), claimed by a MAX on `claim`; a small teardown finishes inline, a large one goes to the
// core's reclaim queue (K.41). FINISH scrubs, gives the slot back (or retires it at kGenMax) and
// releases the owner Domain's reference, which may cascade one level.
//
// A KIND supplies its hooks through `K` (§5.3): what it does at death, its teardown steps, its
// counted right and side count (§4.8), and, for the Domain kind, its table, life and budget.
//
// No reference is released, and no destroy runs, with a table lock held (§4.9, §7.1).
#pragma once

#include <concepts>
#include <cstdint>
#include <utility>

#include "kaos/object/arena.hpp"
#include "kaos/object/flaws.hpp"
#include "kaos/object/handle_table.hpp"
#include "kaos/object/koid.hpp"
#include "kaos/object/object.hpp"
#include "kaos/object/pins.hpp"
#include "kaos/sync/world.hpp"

namespace kaos::object {

using sync::Order;

// §5.1: the table's world, 32-bit words for `refs`, `owner` and the side counts, and the pin
// limit the kernel computes at boot (0xFFFF − (2 × cores + 1)).
template <class W>
concept ObjectWorld = TableWorld<W> && sync::World32<W> && requires {
    { W::pin_limit() } -> std::same_as<u64>;
};

// §5.3, by kind. The kernel's table dispatches on the header's kind; side() is called only for
// a kind whose counted_right is not 0, and the domain_* and charge hooks only on Domain headers.
template <class K>
concept KindTable = requires(ObjectHeader& o, u8 kind, u32 n) {
    { K::counted_right(kind) } -> std::same_as<u32>;
    { K::side(o) } -> std::same_as<u32*>;           // the body's side count (§4.8)
    { K::on_side_zero(o) } -> std::same_as<void>;   // the last holder of the counted right went
    { K::on_kill(o) } -> std::same_as<void>;        // part 1: O(1)
    { K::teardown_small(o) } -> std::same_as<bool>; // at most kStepUnits units to do
    { K::teardown_step(o) } -> std::same_as<bool>;  // at most kStepUnits units; true when all done
    { K::scrub(o) } -> std::same_as<void>;          // poison the body
    { K::domain_table(o) } -> std::same_as<CapTable*>;
    { K::domain_live(o) } -> std::same_as<bool>;
    { K::charge(o, n) } -> std::same_as<Status>;    // §4.13 (counters in P1, limits from P2)
    { K::uncharge(o, n) } -> std::same_as<void>;
};

// kRefLimit (§2.2): 0xFFFF_FFFF − kPinHeadroom, so a count is refused before a carry, with room
// for the adds other cores have made and not yet undone. A world may narrow it for a test.
template <ObjectWorld W>
u32 ref_limit_of()
{
    if constexpr (requires { { W::ref_limit() } -> std::same_as<u32>; })
        return W::ref_limit();
    else
        return u32(0xFFFF'0000u + W::pin_limit());
}

// The current core, for its reclaim queue; a world without cores has one.
template <class W>
u32 core_of()
{
    if constexpr (requires { { W::core() } -> std::convertible_to<u32>; })
        return W::core();
    else
        return 0;
}

// A core's reclaim queue (§4.7): torn objects linked through ObjectHeader::link, each encoded
// kind << 32 | index (0: none). The lock is a leaf.
struct ReclaimQueue {
    u64 head = 0, tail = 0;
    alignas(64) u64 lock = 0;
};

template <ObjectWorld W, KindTable K>
class Kernel {
public:
    static constexpr u32 kKindSlots = 48;   // ABI kinds and the internal ones (§2.1)

    ArenaDesc* arenas[kKindSlots] = {};      // by kind; null: no arena
    KoidSource koids;
    ReclaimQueue* reclaim = nullptr;         // one per core
    u32 cores = 1;

    // ---- slots -------------------------------------------------------------------------------
    ArenaDesc* arena(u8 kind) const { return kind < kKindSlots ? arenas[kind] : nullptr; }
    ObjectHeader& header(u8 kind, u32 index) const { return *arena_header(*arenas[kind], index); }
    u8 kind_of(const ObjectHeader& o) const { return meta_kind(W::load32(&o.meta, Order::relaxed)); }
    u32 index_of(const ObjectHeader& o) const
    {
        const ArenaDesc& a = *arenas[kind_of(o)];
        return u32((reinterpret_cast<u64>(&o) - a.base) / a.slot_bytes);
    }

    // ---- §4.2 pins ---------------------------------------------------------------------------

    // A pin on incarnation `gen`: pinned, gone (Revoked: dead, or another occupant) or limit.
    PinResult try_pin(ObjectHeader& o, u64 gen)
    {
        constexpr PinFlaws F = pin_flaws_of<W>();
        if constexpr (F.check_then_count) {
            const u64 seen = W::load(&o.state, Order::acquire);
            if (generation(seen) != gen || (seen & kDead) != 0) return PinResult::gone;
            W::fetch_add(&o.state, 1, Order::acquire);
            return PinResult::pinned;
        }
        // Count first, and read what was there in the same step.
        const u64 old = W::fetch_add(&o.state, 1, Order::acquire);
        // D8, release builds too: a carry out of the pin field would set dead.
        if (!F.no_pin_guard && (old & kPinMask) >= W::pin_limit()) {
            unpin(o);
            return PinResult::limit;
        }
        if ((old & kDead) == 0 && generation(old) == gen) return PinResult::pinned;
        unpin(o);
        return PinResult::gone;
    }

    void unpin(ObjectHeader& o)
    {
        constexpr PinFlaws F = pin_flaws_of<W>();
        const u64 old = W::fetch_add(&o.state, ~u64{0}, Order::acq_rel);   // −1
        if ((old & kDead) != 0 && (old & kPinMask) == 1 && !F.skip_part2_on_last_unpin)
            part2(o, generation(old));
    }

    // RAII over one pin (§5.2): unpins at scope end; movable, not copyable.
    class Pinned {
    public:
        ObjectHeader* obj = nullptr;
        u64 gen = 0;
        u32 rights = 0;
        u8 kind = 0;

        Pinned() = default;
        Pinned(Kernel* k, ObjectHeader* o, u64 g, u32 r, u8 kd) : obj(o), gen(g), rights(r), kind(kd), k_(k) {}
        Pinned(const Pinned&) = delete;
        Pinned& operator=(const Pinned&) = delete;
        Pinned(Pinned&& p) noexcept { *this = std::move(p); }
        Pinned& operator=(Pinned&& p) noexcept
        {
            if (this != &p) {
                reset();
                obj = std::exchange(p.obj, nullptr);
                gen = p.gen;
                rights = p.rights;
                kind = p.kind;
                k_ = p.k_;
            }
            return *this;
        }
        ~Pinned() { reset(); }
        void reset()
        {
            if (obj) k_->unpin(*std::exchange(obj, nullptr));
        }

    private:
        Kernel* k_ = nullptr;
    };

    // ---- §4.5 references ---------------------------------------------------------------------

    // The caller holds a pin on o (or another reference to it).
    Status add_ref(ObjectHeader& o) { return count_up(&o.refs); }

    // The caller holds a reference to incarnation `gen` and a pin or the reference itself keeps
    // the incarnation named; the last one starts the death.
    void release_ref(ObjectHeader& o, u64 gen)
    {
        constexpr LifeFlaws L = life_flaws_of<W>();
        const u32 old = W::fetch_add32(&o.refs, ~u32{0}, L.release_ref_relaxed ? Order::relaxed : Order::acq_rel);
        if (old == 1) destroy(o, gen);
    }

    // §4.8: the side count of a kind with a counted right, by the same rules as refs.
    Status side_add(ObjectHeader& o) { return count_up(K::side(o)); }
    void side_release(ObjectHeader& o)
    {
        if (W::fetch_add32(K::side(o), ~u32{0}, Order::acq_rel) == 1) K::on_side_zero(o);
    }

    // ---- §4.6 destroy, part 1 ----------------------------------------------------------------

    // Ends incarnation `gen`. The caller holds a pin or a reference on it. Every destroyer but
    // the first for `gen` (or a later one) does nothing.
    void destroy(ObjectHeader& o, u64 gen)
    {
        constexpr PinFlaws F = pin_flaws_of<W>();
        constexpr LifeFlaws L = life_flaws_of<W>();
        if constexpr (L.equality_kill_claim) {
            if (W::exchange(&o.kill_claim, gen, Order::acq_rel) == gen) return;
        } else if constexpr (!L.no_kill_claim && !L.kill_claim_after_add) {
            if (W::fetch_max(&o.kill_claim, gen, Order::acq_rel) >= gen) return;   // ended already
        }
        // One step: dead, and the generation moved on. generation(old) == gen: only the claim's
        // winner can have moved it, and only from gen.
        const u64 old = W::fetch_add(&o.state, kDead + kGenOne, Order::acq_rel);
        if constexpr (L.kill_claim_after_add)
            if (W::fetch_max(&o.kill_claim, gen, Order::acq_rel) >= gen) return;
        K::on_kill(o);
        if constexpr (F.scrub_in_part1) K::scrub(o);
        if ((old & kPinMask) == 0 || F.free_ignoring_pins) part2(o, generation(old) + 1);
    }

    // ---- §4.7 destroy, part 2, and the reclaim queues ----------------------------------------

    // No pin remains. Taken once per death, by the dead incarnation's tag.
    void part2(ObjectHeader& o, u64 tag)
    {
        constexpr PinFlaws F = pin_flaws_of<W>();
        if constexpr (F.plain_claim_flag) {
            if (W::exchange(&o.claim, 1, Order::acq_rel) != 0) return;
        } else if constexpr (F.equality_claim) {
            if (W::exchange(&o.claim, tag, Order::acq_rel) == tag) return;
        } else {
            // A death's tag is above every earlier one: a stale unpinner's older tag loses.
            if (W::fetch_max(&o.claim, tag, Order::acq_rel) >= tag) return;
        }
        set_flags(o, kFlagTorn);
        W::store(&o.cursor, 0, Order::relaxed);
        if (K::teardown_small(o) && K::teardown_step(o))
            finish(o, tag);
        else
            reclaim_push(o);
    }

    // One step of the oldest torn object on `core`'s queue (the reclaim thread's body, §4.7):
    // finished, or pushed back to the tail so one large teardown cannot starve the rest.
    // False if the queue was empty.
    bool reclaim_run_one(u32 core)
    {
        ReclaimQueue& q = reclaim[core];
        W::lock(&q.lock);
        const u64 code = q.head;
        if (code != 0) {
            ObjectHeader& o = header(u8(code >> 32), u32(code));
            q.head = W::load(&o.link, Order::relaxed);
            if (q.head == 0) q.tail = 0;
            W::store(&o.link, 0, Order::relaxed);
        }
        W::unlock(&q.lock);
        if (code == 0) return false;
        ObjectHeader& o = header(u8(code >> 32), u32(code));
        clear_flags(o, kFlagOnReclaim);
        if (K::teardown_step(o))
            finish(o, generation(W::load(&o.state, Order::relaxed)));   // the slot waits for finish
        else
            reclaim_push(o, core);
        return true;
    }

    // ---- §4.4 create ---------------------------------------------------------------------------

    // A new object of `kind`, charged to (and holding a reference on) the Domain at arena index
    // `owner` (0: the kernel), whose body `init(header)` writes, with one handle in `into`
    // carrying `rights`. The caller holds a pin or reference on the owner. `kb` is the core's
    // koid block.
    template <class Init>
    Status create(u8 kind, u32 owner, Init&& init, u32 rights, CapTable& into, KoidBlock& kb, u64& h)
    {
        ArenaDesc* a = arena(kind);
        if (!a) return Status::invalid;
        ObjectHeader* ow = owner ? &header(u8(Kind::domain), owner) : nullptr;
        if (ow)
            if (Status s = K::charge(*ow, 1); s != Status::ok) return s;
        const u32 i = arena_take<W>(*a);
        if (i == 0) {
            if (ow) K::uncharge(*ow, 1);
            return Status::no_memory;
        }
        if (ow)
            if (Status s = add_ref(*ow); s != Status::ok) {
                arena_give<W>(*a, i);   // dead and never named: straight back
                K::uncharge(*ow, 1);
                return s;
            }
        // The slot is dead; late rejected pins may come and go. Nothing reads the body until the
        // release below.
        ObjectHeader& o = *arena_header(*a, i);
        W::store32(&o.meta, make_meta(kind, 0), Order::relaxed);
        init(o);
        const u64 koid = next_koid<W>(koids, kb);
        W::store(&o.koid, koid, Order::relaxed);
        W::store32(&o.refs, 1, Order::relaxed);   // the handle below: no one else can name it yet
        if (K::counted_right(kind) & rights) W::store32(K::side(o), 1, Order::relaxed);
        W::store32(&o.owner, owner, Order::relaxed);
        W::store(&o.cursor, 0, Order::relaxed);
        if constexpr (pin_flaws_of<W>().plain_claim_flag) W::store(&o.claim, 0, Order::relaxed);
        // Publish: alive at the generation destroy already moved to. Pins left by late rejected
        // try_pins stay counted for their owners to give back.
        const u64 gen = generation(W::fetch_add(&o.state, u64{0} - kDead, Order::release));
        if (Status s = table_install<W>(into, kind, i, gen, rights, koid, h); s != Status::ok) {
            destroy(o, gen);   // never named: ends here, and gives back the charge and the owner
            return s;
        }
        return Status::ok;
    }

    // ---- §4.3 lookup, §4.9 the capability operations -----------------------------------------

    // `kind` 0 accepts any kind. Statuses in Athanor's order: handle, rights, then the pin.
    Status lookup(const CapTable& t, u64 h, u8 kind, u32 need, Pinned& out)
    {
        Resolved r;
        if (Status s = resolve<W>(t, h, kind, need, r); s != Status::ok) return s;
        ObjectHeader& o = header(r.kind, r.index);
        switch (try_pin(o, r.gen)) {
            case PinResult::pinned: out = Pinned(this, &o, r.gen, r.rights, r.kind); return Status::ok;
            case PinResult::limit: return Status::limit;
            case PinResult::gone: break;
        }
        return Status::revoked;
    }

    // A new handle in `t` for incarnation `gen` of o, which the caller pins or references. With
    // `take_ref` the handle takes a new reference (and a side count if `rights` has the kind's
    // counted right); without, the caller hands over one it holds (a capability moved out of a
    // call), which it keeps if the install fails.
    Status install(CapTable& t, ObjectHeader& o, u64 gen, u32 rights, bool take_ref, u64& h)
    {
        const u8 kind = kind_of(o);
        const bool counted = (K::counted_right(kind) & rights) != 0;
        if (take_ref) {
            if (Status s = add_ref(o); s != Status::ok) return s;
            if (counted)
                if (Status s = side_add(o); s != Status::ok) {
                    release_ref(o, gen);
                    return s;
                }
        }
        const Status s = table_install<W>(t, kind, index_of(o), gen, rights, W::load(&o.koid, Order::relaxed), h);
        if (s != Status::ok && take_ref) {
            if (counted) side_release(o);
            release_ref(o, gen);
        }
        return s;
    }

    // Closes `h`; with `destroy` (the handle must carry DESTROY) also ends the object. Works on
    // a dead object's handle. A Domain's record is not ended by a close (its life ends by
    // domain_kill, M11); the close releases the handle's reference only.
    Status cap_close(CapTable& t, u64 h, bool destroy_it)
    {
        constexpr LifeFlaws L = life_flaws_of<W>();
        Resolved c;
        if (Status s = table_close<W>(t, h, destroy_it, c); s != Status::ok) return s;
        ObjectHeader& o = header(c.kind, c.index);
        const bool counted = (K::counted_right(c.kind) & c.rights) != 0;
        if constexpr (L.close_releases_unpinned) {
            if (counted) side_release(o);
            if (destroy_it && c.kind != u8(Kind::domain)) destroy(o, c.gen);
            release_ref(o, c.gen);
            return Status::ok;
        }
        // The pin tells whether that incarnation still lives; if it died, its count is not ours
        // to touch (§4.5). A pin refused at the limit is transient (pins last one step): retry.
        PinResult r;
        while ((r = try_pin(o, c.gen)) == PinResult::limit) {
        }
        if (r == PinResult::pinned) {
            if (counted) side_release(o);
            if (destroy_it && c.kind != u8(Kind::domain)) destroy(o, c.gen);
            release_ref(o, c.gen);
            unpin(o);
        }
        return Status::ok;
    }

    // Rights become `rights & mask`; a mask that is not a subset is refused no_rights.
    Status cap_attenuate(CapTable& t, u64 h, u32 mask)
    {
        u32 dropped;
        Resolved r;
        if (Status s = table_attenuate<W>(t, h, mask, dropped, &r); s != Status::ok) return s;
        if constexpr (!life_flaws_of<W>().side_kept_on_attenuate) {
            if (dropped & K::counted_right(r.kind)) {
                ObjectHeader& o = header(r.kind, r.index);
                if (try_pin(o, r.gen) == PinResult::pinned) {   // dead: nothing to release
                    side_release(o);
                    unpin(o);
                }
            }
        }
        return Status::ok;
    }

    // A copy of `h` with `rights` (a subset of its own) into the table of the Domain that
    // `target` names (with MANAGE), or into `t` itself when `target` is 0.
    Status cap_copy(CapTable& t, u64 h, u32 rights, u64 target, u64& out)
    {
        Pinned src;
        if (Status s = lookup(t, h, 0, kRightGrant, src); s != Status::ok) return s;
        if (src.kind == u8(Kind::reply_token) || src.kind == u8(Kind::stop)) return Status::no_rights;
        if (rights & ~src.rights) return Status::no_rights;
        CapTable* into = &t;
        Pinned dst;
        if (target != 0) {
            if (Status s = lookup(t, target, u8(Kind::domain), kRightManage, dst); s != Status::ok) return s;
            if (!K::domain_live(*dst.obj)) return Status::revoked;
            into = K::domain_table(*dst.obj);
        }
        return install(*into, *src.obj, src.gen, rights, true, out);
    }

private:
    // add_ref's rule, for refs and side counts: refused at the limit, and from 0 (terminal).
    Status count_up(u32* c)
    {
        const u32 old = W::fetch_add32(c, 1, Order::relaxed);
        if (old >= ref_limit_of<W>()) {
            W::fetch_add32(c, ~u32{0}, Order::relaxed);
            return Status::limit;
        }
        if (old == 0 && !life_flaws_of<W>().add_ref_revives) {
            // The last count was already dropped: the object (or side) is ending. Give it back;
            // the undo calls no destroy, so it cannot start a second death.
            W::fetch_add32(c, ~u32{0}, Order::relaxed);
            return Status::revoked;
        }
        return Status::ok;
    }

    void set_flags(ObjectHeader& o, u8 f)
    {
        const u32 m = W::load32(&o.meta, Order::relaxed);
        W::store32(&o.meta, m | u32{f} << 8, Order::relaxed);
    }
    void clear_flags(ObjectHeader& o, u8 f)
    {
        const u32 m = W::load32(&o.meta, Order::relaxed);
        W::store32(&o.meta, m & ~(u32{f} << 8), Order::relaxed);
    }

    void reclaim_push(ObjectHeader& o) { reclaim_push(o, core_of<W>() % cores); }
    void reclaim_push(ObjectHeader& o, u32 core)
    {
        KAOS_WORLD_ASSERT(W, reclaim != nullptr);
        set_flags(o, kFlagOnReclaim);
        const u8 kind = kind_of(o);
        const u64 code = u64{kind} << 32 | index_of(o);
        ReclaimQueue& q = reclaim[core];
        W::lock(&q.lock);
        W::store(&o.link, 0, Order::relaxed);
        if (q.tail)
            W::store(&header(u8(q.tail >> 32), u32(q.tail)).link, code, Order::relaxed);
        else
            q.head = code;
        q.tail = code;
        W::unlock(&q.lock);
    }

    // The end of a death: the body poisoned, the slot given back or retired, the owner's
    // charge and reference released (the last may end the owner's record: one level, since a
    // Domain's teardown is never small, §4.7).
    void finish(ObjectHeader& o, u64 tag)
    {
        constexpr PinFlaws F = pin_flaws_of<W>();
        if constexpr (!F.scrub_in_part1) K::scrub(o);
        ArenaDesc& a = *arenas[kind_of(o)];
        const u32 index = index_of(o);
        const u32 owner = W::load32(&o.owner, Order::relaxed);
        W::store(&o.koid, 0, Order::relaxed);
        ObjectHeader* ow = owner ? &header(u8(Kind::domain), owner) : nullptr;
        if (ow) K::uncharge(*ow, 1);
        if (!F.never_retire && tag >= F.generation_max) {
            set_flags(o, kFlagRetired);   // D8: never reused, never wrapped
            arena_retire<W>(a);
        } else {
            arena_give<W>(a, index);
            W::signal(kSlotFree);
        }
        // A Domain record ends only at its last reference, so the owner is alive at the
        // generation its state word holds now.
        if (ow) release_ref(*ow, generation(W::load(&ow->state, Order::relaxed)));
    }
};

}  // namespace kaos::object
