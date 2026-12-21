// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-02.3 §8.1 for M4.pins: pins, references, the two-part destroy and the capability
// operations over the host world, through the public interface (§5.2), with §6's rows that need
// a pin; the three destroyers of one incarnation and a late one for the last; a stale close;
// counted rights; an owner Domain's record ending after its last object; the reclaim queue; a
// slot retired at the (narrowed) generation limit; and pinned readers racing destroy and reuse.
// KAOS_PINS_FLAW builds one deliberate flaw in, for the controls.
#include <kaos/object/kernel.hpp>
#include <kaos/sync/native_world.hpp>

#include <kaos/ktest/ktest.hpp>

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <set>
#include <thread>
#include <vector>

using namespace kaos::object;

namespace {

std::set<void*> g_frames;
long g_fail_frames = -1;   // the n-th next table frame allocation fails
u64 g_pin_limit = 0xFFFF - 9;
u32 g_ref_limit = 0xFFFF'FFFF - 9;

struct HostWorld : kaos::sync::NativeWorld {
    static u64 table_frame_alloc()
    {
        if (g_fail_frames == 0) return 0;
        if (g_fail_frames > 0) g_fail_frames--;
        void* p = std::aligned_alloc(4096, 4096);
        std::memset(p, 0, 4096);
        g_frames.insert(p);
        return reinterpret_cast<u64>(p);
    }
    static void* table_frame(u64 f) { return reinterpret_cast<void*>(f); }
    static void table_frame_free(u64 f)
    {
        g_frames.erase(reinterpret_cast<void*>(f));
        std::free(reinterpret_cast<void*>(f));
    }
    static u64 pin_limit() { return g_pin_limit; }
    static u32 ref_limit() { return g_ref_limit; }
};

#ifndef KAOS_PINS_FLAW
#define KAOS_PINS_FLAW 0
#endif
struct TestWorld : HostWorld {
    static constexpr LifeFlaws life_flaws{
        .add_ref_revives = KAOS_PINS_FLAW == 3,
        .no_kill_claim = KAOS_PINS_FLAW == 1,
        .close_releases_unpinned = KAOS_PINS_FLAW == 2,
        .side_kept_on_attenuate = KAOS_PINS_FLAW == 5,
    };
    static constexpr PinFlaws pin_flaws{.no_pin_guard = KAOS_PINS_FLAW == 4};
};
struct GenWorld : HostWorld {   // generations retire at 3
    static constexpr PinFlaws pin_flaws{.generation_max = 3};
};

// Every test kind has this body. The Domain uses `table`, `live` and `charged`; the Endpoint's
// counted right is REPLY; `work` is the teardown's units, one a step.
struct Body {
    u32 side;
    u32 work;
    u64 payload;
    u64 live;
    u64 charged;
    CapTable table;
};
constexpr u32 kSlotBytes = 256;
static_assert(kHeaderBytes + sizeof(Body) <= kSlotBytes);
constexpr u64 kPoison = 0xdead'dead'dead'deadull;

Body& body(ObjectHeader& o) { return *reinterpret_cast<Body*>(&o + 1); }
using NW = kaos::sync::NativeWorld;

std::atomic<int> g_kills, g_scrubs, g_steps, g_side_zero;

struct TestKinds {
    static u32 counted_right(u8 kind) { return kind == u8(Kind::endpoint) ? u32{KAOS_RIGHT_REPLY} : 0; }
    static u32* side(ObjectHeader& o) { return &body(o).side; }
    static void on_side_zero(ObjectHeader&) { g_side_zero++; }
    static void on_kill(ObjectHeader&) { g_kills++; }
    static bool teardown_small(ObjectHeader& o) { return NW::load32(&body(o).work, Order::relaxed) <= 1; }
    static bool teardown_step(ObjectHeader& o)
    {
        g_steps++;
        u32 w = NW::load32(&body(o).work, Order::relaxed);
        if (w > 0) NW::store32(&body(o).work, --w, Order::relaxed);
        if (w == 0 && meta_kind(NW::load32(&o.meta, Order::relaxed)) == u8(Kind::domain))
            table_release<HostWorld>(body(o).table);   // the reap's Leaves phase (§4.12)
        return w == 0;
    }
    static void scrub(ObjectHeader& o)
    {
        g_scrubs++;
        NW::store(&body(o).payload, kPoison, Order::relaxed);
    }
    static CapTable* domain_table(ObjectHeader& o) { return &body(o).table; }
    static bool domain_live(ObjectHeader& o) { return NW::load(&body(o).live, Order::relaxed) != 0; }
    static Status charge(ObjectHeader& o, u32 n)
    {
        NW::fetch_add(&body(o).charged, n, Order::relaxed);
        return Status::ok;
    }
    static void uncharge(ObjectHeader& o, u32 n) { NW::fetch_add(&body(o).charged, u64{0} - n, Order::relaxed); }
};

constexpr u8 kDom = u8(Kind::domain), kMem = u8(Kind::memory), kEp = u8(Kind::endpoint),
             kSig = u8(Kind::signal), kReply = u8(Kind::reply_token);
constexpr u32 kAll = kRightGrant | kRightDestroy | kRightInspect | kRightManage;

// A kernel with arenas for Domain, Memory, Endpoint, ReplyToken (64 slots each, reuse delay 64)
// and Signal (one usable slot, so every create reuses it), one reclaim queue and a table.
template <class W>
struct Fixture {
    Kernel<W, TestKinds> k;
    ReclaimQueue rq[1];
    ArenaDesc a[5];
    std::vector<void*> mem;
    CapTable t;
    KoidBlock kb;

    Fixture()
    {
        g_kills = g_scrubs = g_steps = g_side_zero = 0;
        const u8 kinds[5] = {kDom, kMem, kEp, kReply, kSig};
        for (int i = 0; i < 5; i++) {
            const u32 cap = kinds[i] == kSig ? 2 : 64;
            const std::size_t bytes = (std::size_t{cap} * kSlotBytes + 4095) & ~std::size_t{4095};
            void* m = std::aligned_alloc(4096, bytes);
            std::memset(m, 0, bytes);
            mem.push_back(m);
            a[i].kind = kinds[i];
            a[i].slot_bytes = kSlotBytes;
            a[i].capacity = cap;
            a[i].base = reinterpret_cast<u64>(m);
            k.arenas[kinds[i]] = &a[i];
        }
        k.reclaim = rq;
        k.cores = 1;
        table_init<W>(t);
    }
    ~Fixture()
    {
        table_release<W>(t);
        for (void* m : mem) std::free(m);
    }
    ArenaDesc& arena(u8 kind) { return *k.arenas[kind]; }

    // A new object of `kind` with `work` teardown units; the handle in `into` (default: t).
    Status make(u8 kind, u32 rights, u64& h, u32 work = 0, u32 owner = 0, CapTable* into = nullptr)
    {
        return k.create(
            kind, owner,
            [&](ObjectHeader& o) {
                Body& b = body(o);
                W::store32(&b.work, work, Order::relaxed);
                W::store32(&b.side, 0, Order::relaxed);
                W::store(&b.live, 1, Order::relaxed);
                W::store(&b.charged, 0, Order::relaxed);
                W::store(&b.payload, generation(W::load(&o.state, Order::relaxed)), Order::relaxed);
                if (kind == kDom) table_init<W>(b.table);
            },
            rights, into ? *into : t, kb, h);
    }
    // The header a live handle names.
    ObjectHeader& obj(u64 h)
    {
        Resolved r{};
        resolve<W>(t, h, 0, 0, r);
        return k.header(r.kind, r.index);
    }
    u32 refs(ObjectHeader& o) { return W::load32(&o.refs, Order::relaxed); }
    u64 state(ObjectHeader& o) { return W::load(&o.state, Order::relaxed); }
};
using F = Fixture<TestWorld>;
using Pinned = Kernel<TestWorld, TestKinds>::Pinned;

}  // namespace

KTEST_CASE(pins, create_lookup_close)
{
    F f;
    u64 h;
    REQUIRE(f.make(kMem, kRightGrant | kRightInspect, h) == Status::ok);
    ObjectHeader& o = f.obj(h);
    const u64 g = generation(f.state(o));
    CHECK(g == 1 && f.refs(o) == 1 && o.koid != 0);
    {
        Pinned p;
        REQUIRE(f.k.lookup(f.t, h, kMem, kRightInspect, p) == Status::ok);
        CHECK(p.obj == &o && p.gen == g && p.kind == kMem && p.rights == (kRightGrant | kRightInspect));
        CHECK((f.state(o) & kPinMask) == 1);
        Pinned q = std::move(p);   // one pin, moved
        CHECK(p.obj == nullptr && (f.state(o) & kPinMask) == 1);
    }
    CHECK((f.state(o) & kPinMask) == 0);
    Pinned p;
    CHECK(f.k.lookup(f.t, h, kEp, 0, p) == Status::bad_handle);             // wrong kind
    CHECK(f.k.lookup(f.t, h, kMem, kRightManage, p) == Status::no_rights);  // rights missing
    CHECK(f.k.cap_close(f.t, h, false) == Status::ok);                       // the last reference
    CHECK(g_kills == 1 && g_scrubs == 1 && f.arena(kMem).free_count == 1);
    CHECK((f.state(o) & kDead) && generation(f.state(o)) == g + 1 && o.koid == 0);
    CHECK(f.k.lookup(f.t, h, kMem, 0, p) == Status::revoked);                // closed since
    CHECK(f.k.cap_close(f.t, h, false) == Status::revoked);
}

KTEST_CASE(pins, copies_and_references)
{
    F f;
    u64 h, c, n;
    REQUIRE(f.make(kMem, kRightGrant | kRightInspect, h) == Status::ok);
    ObjectHeader& o = f.obj(h);
    REQUIRE(f.k.cap_copy(f.t, h, kRightInspect, 0, c) == Status::ok);
    CHECK(f.refs(o) == 2);
    CHECK(f.k.cap_copy(f.t, h, kRightDestroy, 0, n) == Status::no_rights);   // not a subset
    CHECK(f.k.cap_copy(f.t, c, kRightInspect, 0, n) == Status::no_rights);   // no GRANT
    CHECK(f.refs(o) == 2 && (f.state(o) & kPinMask) == 0);
    CHECK(f.k.cap_close(f.t, h, false) == Status::ok);
    CHECK(g_kills == 0 && f.refs(o) == 1);
    Pinned p;
    CHECK(f.k.lookup(f.t, c, kMem, kRightInspect, p) == Status::ok);
    p.reset();
    CHECK(f.k.cap_close(f.t, c, false) == Status::ok);
    CHECK(g_kills == 1 && f.arena(kMem).free_count == 1);

    u64 r;   // ReplyToken: never copyable, whatever the rights
    REQUIRE(f.make(kReply, kRightGrant, r) == Status::ok);
    CHECK(f.k.cap_copy(f.t, r, kRightGrant, 0, n) == Status::no_rights);
}

KTEST_CASE(pins, destroy_by_close)
{
    F f;
    u64 h, c;
    REQUIRE(f.make(kMem, kRightGrant | kRightDestroy, h) == Status::ok);
    ObjectHeader& o = f.obj(h);
    REQUIRE(f.k.cap_copy(f.t, h, kRightGrant, 0, c) == Status::ok);
    CHECK(f.k.cap_close(f.t, c, true) == Status::no_rights);   // DESTROY flag, no right
    Pinned p;
    CHECK(f.k.lookup(f.t, c, kMem, 0, p) == Status::ok);       // left open
    p.reset();
    CHECK(f.k.cap_close(f.t, h, true) == Status::ok);          // ends it with a handle left
    CHECK(g_kills == 1 && f.arena(kMem).free_count == 1);
    CHECK(f.k.lookup(f.t, c, kMem, 0, p) == Status::revoked);  // object dead
    const u32 left = f.refs(o);
    CHECK(f.k.cap_close(f.t, c, false) == Status::ok);         // a dead object's handle closes
    CHECK(f.refs(o) == left && g_kills == 1);                  // and releases nothing
}

KTEST_CASE(pins, destroyers)
{
    F f;
    u64 h, c;
    REQUIRE(f.make(kSig, kRightGrant | kRightDestroy, h) == Status::ok);
    ObjectHeader& o = f.obj(h);
    const u64 g = generation(f.state(o));
    REQUIRE(f.k.cap_copy(f.t, h, kRightGrant, 0, c) == Status::ok);
    Pinned p;
    REQUIRE(f.k.lookup(f.t, h, kSig, 0, p) == Status::ok);
    CHECK(f.k.cap_close(f.t, c, false) == Status::ok);
    // An explicit DESTROY, then the last reference, then a reaper: three destroyers of g.
    CHECK(f.k.cap_close(f.t, h, true) == Status::ok);
    f.k.destroy(o, g);
    CHECK_MSG(generation(f.state(o)) == g + 1, "the generation moved twice for one death");
    CHECK(g_kills == 1 && (f.state(o) & kDead) && g_scrubs == 0);   // part 2 waits for the pin
    p.reset();
    CHECK(g_scrubs == 1 && f.arena(kSig).free_count == 1);
    // The slot is reused at g + 1; a late destroyer for g does nothing to it.
    u64 n;
    REQUIRE(f.make(kSig, kRightGrant, n) == Status::ok);
    CHECK(&f.obj(n) == &o && generation(f.state(o)) == g + 1);
    f.k.destroy(o, g);
    CHECK(!(f.state(o) & kDead) && generation(f.state(o)) == g + 1 && g_kills == 1);
}

KTEST_CASE(pins, stale_close)
{
    F f;
    u64 h, c, n;
    REQUIRE(f.make(kSig, kRightGrant | kRightDestroy, h) == Status::ok);
    REQUIRE(f.k.cap_copy(f.t, h, kRightGrant, 0, c) == Status::ok);
    ObjectHeader& o = f.obj(h);
    CHECK(f.k.cap_close(f.t, h, true) == Status::ok);   // g dies; c still names it
    REQUIRE(f.make(kSig, kRightGrant, n) == Status::ok);
    REQUIRE(&f.obj(n) == &o);                            // g + 1 in the same slot
    CHECK(f.k.cap_close(f.t, c, false) == Status::ok);
    CHECK_MSG(f.refs(o) == 1 && !(f.state(o) & kDead), "a stale close released the next incarnation's reference");
}

KTEST_CASE(pins, add_ref_from_zero)
{
    F f;
    u64 h;
    REQUIRE(f.make(kMem, kRightGrant, h) == Status::ok);
    Pinned p;
    REQUIRE(f.k.lookup(f.t, h, kMem, 0, p) == Status::ok);
    ObjectHeader& o = *p.obj;
    CHECK(f.k.cap_close(f.t, h, false) == Status::ok);   // the last reference: dying, still pinned
    CHECK_MSG(f.k.add_ref(o) == Status::revoked && f.refs(o) == 0, "a dying object was revived");
    p.reset();
    CHECK(g_kills == 1 && g_scrubs == 1);
}

KTEST_CASE(pins, limits)
{
    F f;
    u64 h, c;
    REQUIRE(f.make(kMem, kRightGrant, h) == Status::ok);
    ObjectHeader& o = f.obj(h);
    g_pin_limit = 3;
    {
        Pinned p[4];
        for (int i = 0; i < 3; i++) CHECK(f.k.lookup(f.t, h, kMem, 0, p[i]) == Status::ok);
        const Status s = f.k.lookup(f.t, h, kMem, 0, p[3]);
        CHECK_MSG(s == Status::limit && (f.state(o) & kPinMask) == 3, "a pin was counted past the limit");
    }
    g_pin_limit = 0xFFFF - 9;
    CHECK((f.state(o) & kPinMask) == 0);
    g_ref_limit = 3;
    CHECK(f.k.cap_copy(f.t, h, kRightGrant, 0, c) == Status::ok);
    CHECK(f.k.cap_copy(f.t, h, kRightGrant, 0, c) == Status::ok);
    CHECK(f.refs(o) == 3);
    CHECK(f.k.cap_copy(f.t, h, kRightGrant, 0, c) == Status::limit);
    CHECK(f.refs(o) == 3);
    g_ref_limit = 0xFFFF'FFFF - 9;
}

KTEST_CASE(pins, counted_rights)
{
    F f;
    const u32 kReplyR = KAOS_RIGHT_REPLY;
    u64 h, a, b;
    REQUIRE(f.make(kEp, kRightGrant | kReplyR, h) == Status::ok);
    ObjectHeader& o = f.obj(h);
    CHECK(body(o).side == 1);                                         // the creator's REPLY
    REQUIRE(f.k.cap_copy(f.t, h, kRightGrant | kReplyR, 0, a) == Status::ok);
    REQUIRE(f.k.cap_copy(f.t, h, kRightGrant, 0, b) == Status::ok);  // without REPLY: not counted
    CHECK(body(o).side == 2 && f.refs(o) == 3);
    CHECK(f.k.cap_attenuate(f.t, h, kRightGrant | kReplyR | kRightDestroy) == Status::no_rights);
    CHECK(f.k.cap_attenuate(f.t, h, kRightGrant) == Status::ok);     // drops REPLY
    CHECK_MSG(body(o).side == 1, "attenuate kept a dropped counted right");
    CHECK(f.k.cap_close(f.t, a, false) == Status::ok);               // the last REPLY holder
    CHECK(body(o).side == 0 && g_side_zero == 1 && g_kills == 0);
}

KTEST_CASE(pins, owner_record)
{
    F f;
    u64 d, m, mc;
    REQUIRE(f.make(kDom, kAll, d) == Status::ok);
    ObjectHeader& dom = f.obj(d);
    const u32 di = f.k.index_of(dom);
    {
        Pinned p;   // the maker pins its owner Domain while it creates
        REQUIRE(f.k.lookup(f.t, d, kDom, 0, p) == Status::ok);
        REQUIRE(f.make(kMem, kRightGrant, m, 0, di) == Status::ok);
    }
    ObjectHeader& mem = f.obj(m);
    CHECK(f.refs(dom) == 2 && body(dom).charged == 1 && mem.owner == di);
    // Into the Domain's own table, by its handle (MANAGE).
    REQUIRE(f.k.cap_copy(f.t, m, kRightGrant, d, mc) == Status::ok);
    CHECK(f.refs(mem) == 2);
    NW::store(&body(dom).live, 0, Order::relaxed);   // dying: refuses copies into it
    u64 n;
    CHECK(f.k.cap_copy(f.t, m, kRightGrant, d, n) == Status::revoked);
    CHECK(f.k.cap_close(body(dom).table, mc, false) == Status::ok);
    CHECK(f.k.cap_close(f.t, d, true) == Status::ok);   // a Domain's record is not ended by a close
    CHECK(f.refs(dom) == 1 && !(f.state(dom) & kDead));
    CHECK(f.k.cap_close(f.t, m, false) == Status::ok);   // the last object: then the record
    CHECK(g_kills == 2 && body(dom).charged == 0 && (f.state(dom) & kDead));
    CHECK(f.arena(kDom).free_count == 1 && f.arena(kMem).free_count == 1 && body(dom).table.dir == 0);
}

KTEST_CASE(pins, reclaim_queue)
{
    F f;
    u64 h, s;
    REQUIRE(f.make(kMem, kRightGrant, h, 3) == Status::ok);   // three steps of teardown
    REQUIRE(f.make(kMem, kRightGrant, s) == Status::ok);
    ObjectHeader& o = f.obj(h);
    CHECK(f.k.cap_close(f.t, h, false) == Status::ok);
    CHECK(g_kills == 1 && f.arena(kMem).free_count == 0);    // queued, not freed
    CHECK(meta_flags(o.meta) & kFlagTorn && meta_flags(o.meta) & kFlagOnReclaim);
    int runs = 0;
    while (f.k.reclaim_run_one(0)) runs++;
    CHECK(runs == 3 && g_steps == 3 && g_scrubs == 1 && f.arena(kMem).free_count == 1);
    CHECK(!(meta_flags(o.meta) & kFlagOnReclaim));
    CHECK(f.k.cap_close(f.t, s, false) == Status::ok);       // small: inline
    CHECK(f.arena(kMem).free_count == 2 && !f.k.reclaim_run_one(0));
}

KTEST_CASE(pins, create_failures)
{
    F f;
    u64 h[2];
    REQUIRE(f.make(kSig, kRightGrant, h[0]) == Status::ok);
    CHECK(f.make(kSig, kRightGrant, h[1]) == Status::no_memory);   // arena exhausted
    CapTable fresh;
    REQUIRE(table_init<TestWorld>(fresh) == Status::ok);
    g_fail_frames = 0;                                               // its first leaf is refused
    CHECK(f.make(kMem, kRightGrant, h[1], 0, 0, &fresh) == Status::no_memory);
    g_fail_frames = -1;
    CHECK(g_kills == 1 && g_scrubs == 1 && f.arena(kMem).free_count == 1);   // ended at once
    table_release<TestWorld>(fresh);
}

KTEST_CASE(pins, generation_retirement)
{
    Fixture<GenWorld> f;
    for (u64 g = 1; g <= 2; g++) {
        u64 h;
        REQUIRE(f.make(kSig, kRightGrant, h) == Status::ok);
        ObjectHeader& o = f.obj(h);
        CHECK(generation(f.state(o)) == g);
        CHECK(f.k.cap_close(f.t, h, false) == Status::ok);
        if (g == 2) CHECK(meta_flags(o.meta) & kFlagRetired);
    }
    CHECK(f.arena(kSig).retired == 1 && f.arena(kSig).free_count == 0);
    u64 h;
    CHECK(f.make(kSig, kRightGrant, h) == Status::no_memory);   // never handed out again
}

KTEST_CASE(pins, readers_race_destroy)
{
    F f;
    std::atomic<u64> cur{0};
    std::atomic<bool> stop{false};
    std::atomic<long> pinned{0}, bad{0};
    std::vector<std::thread> readers;
    for (int i = 0; i < 3; i++)
        readers.emplace_back([&] {
            while (!stop.load(std::memory_order_relaxed)) {
                Pinned p;
                const Status s = f.k.lookup(f.t, cur.load(std::memory_order_acquire), kMem, 0, p);
                if (s != Status::ok) continue;
                pinned++;
                // Under a pin, the incarnation's contents: never poison, never the next occupant.
                if (NW::load(&body(*p.obj).payload, Order::relaxed) != p.gen) bad++;
            }
        });
    constexpr int kRounds = 20000;
    int made = 0;
    for (int i = 0; i < kRounds; i++) {
        u64 h;
        if (f.make(kMem, kRightGrant | kRightDestroy, h) != Status::ok) continue;
        made++;
        cur.store(h, std::memory_order_release);
        for (int y = 0; y < 8; y++) std::this_thread::yield();
        f.k.cap_close(f.t, h, true);
    }
    stop = true;
    for (auto& t : readers) t.join();
    CHECK(made == kRounds && bad == 0 && pinned > 0);
    CHECK(g_kills == kRounds && g_scrubs == kRounds);
    CHECK(f.arena(kMem).free_count + 0u == f.arena(kMem).hwm - 1u);
}
