// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-02.3 §8.1 for M4.arenas: the header layout, handles and §6's handle statuses, the table's
// growth to 65 535 slots and its retirement of a slot at the (narrowed) generation limit, the
// seqlock under concurrent close and install, arenas and their FIFO reuse delay, koids, and the
// boot profile with a crafted input failing each boot check.
#include <kaos/object/arena.hpp>
#include <kaos/object/handle_table.hpp>
#include <kaos/object/koid.hpp>
#include <kaos/object/profile.hpp>
#include <kaos/sync/native_world.hpp>

#include <kaos/ktest/ktest.hpp>

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <set>
#include <thread>
#include <vector>

using namespace kaos::object;

namespace {

// Table frames from the host heap; frame "numbers" are their addresses. `fail_after` makes the
// n-th next allocation fail.
struct Frames {
    std::set<void*> live;
    long fail_after = -1;
    std::size_t allocs = 0;
};
Frames g_frames;

struct HostWorld : kaos::sync::NativeWorld {
    static u64 table_frame_alloc()
    {
        if (g_frames.fail_after == 0) return 0;
        if (g_frames.fail_after > 0) g_frames.fail_after--;
        void* p = std::aligned_alloc(4096, 4096);
        std::memset(p, 0, 4096);
        g_frames.live.insert(p);
        g_frames.allocs++;
        return reinterpret_cast<u64>(p);
    }
    static void* table_frame(u64 f) { return reinterpret_cast<void*>(f); }
    static void table_frame_free(u64 f)
    {
        g_frames.live.erase(reinterpret_cast<void*>(f));
        std::free(reinterpret_cast<void*>(f));
    }
};
#ifndef KAOS_OBJECTS_FLAW
#define KAOS_OBJECTS_FLAW 0
#endif
struct TestWorld : HostWorld {
    static constexpr TableFlaws table_flaws{
        .close_keeps_generation = KAOS_OBJECTS_FLAW == 1,
        .no_reuse_delay = KAOS_OBJECTS_FLAW == 2,
    };
};
struct NarrowWorld : HostWorld {
    static constexpr u64 slot_gen_max = 4;
};
static_assert(TableWorld<HostWorld>);
using W = TestWorld;

constexpr u8 kMem = u8(Kind::memory), kEp = u8(Kind::endpoint);

}  // namespace

KTEST_CASE(objects, layout)
{
    CHECK(sizeof(ObjectHeader) == 64);
    CHECK(generation(kFreshState) == 1 && (kFreshState & kDead) && (kFreshState & kPinMask) == 0);
    CHECK(make_handle(5, 7) == (u64{5} << 24 | 7));
    CHECK(handle_slot(make_handle(5, 7)) == 7 && handle_gen(make_handle(5, 7)) == 5);
    const u64 w0 = make_w0(kSlotGenMax, 18, SlotState::live);
    CHECK(w0_gen(w0) == kSlotGenMax && w0_kind(w0) == 18 && w0_state(w0) == SlotState::live);
}

KTEST_CASE(objects, handle_statuses)
{
    CapTable t;
    REQUIRE(table_init<W>(t) == Status::ok);
    Resolved r{};
    CHECK(resolve<W>(t, 0, kMem, 0, r) == Status::bad_handle);                     // null handle
    CHECK(resolve<W>(t, make_handle(1, 5), kMem, 0, r) == Status::bad_handle);     // leaf not allocated
    u64 h;
    REQUIRE(table_install<W>(t, kMem, 42, 7, kRightGrant | kRightDestroy, 1234, h) == Status::ok);
    CHECK(handle_slot(h) == 1 && handle_gen(h) == 1);                              // slot 0 never issued
    REQUIRE(resolve<W>(t, h, kMem, kRightGrant, r) == Status::ok);
    CHECK(r.kind == kMem && r.index == 42 && r.gen == 7 && r.koid == 1234);
    CHECK(resolve<W>(t, h, 0, 0, r) == Status::ok);                                // any kind
    CHECK(resolve<W>(t, h | u64{1} << 16, kMem, 0, r) == Status::bad_handle);      // bits 16-23 set
    CHECK(resolve<W>(t, make_handle(0, 0), kMem, 0, r) == Status::bad_handle);     // slot 0
    CHECK(resolve<W>(t, h, kEp, 0, r) == Status::bad_handle);                      // wrong kind
    CHECK(resolve<W>(t, h, kMem, kRightManage, r) == Status::no_rights);
    CHECK(resolve<W>(t, make_handle(2, 1), kMem, 0, r) == Status::bad_handle);     // never issued
    CHECK(resolve<W>(t, make_handle(1, 2), kMem, 0, r) == Status::bad_handle);     // empty slot

    // Attenuate: a subset only; the handle keeps its number.
    u32 dropped;
    CHECK(table_attenuate<W>(t, h, kRightManage, dropped) == Status::no_rights);
    REQUIRE(table_attenuate<W>(t, h, kRightGrant, dropped) == Status::ok);
    CHECK(dropped == kRightDestroy);
    CHECK(resolve<W>(t, h, kMem, kRightDestroy, r) == Status::no_rights);
    // Close with destroy but no DESTROY right: refused, handle left open.
    Resolved c{};
    CHECK(table_close<W>(t, h, true, c) == Status::no_rights);
    CHECK(resolve<W>(t, h, kMem, 0, r) == Status::ok);
    REQUIRE(table_close<W>(t, h, false, c) == Status::ok);
    CHECK(c.index == 42 && c.gen == 7 && c.rights == kRightGrant);
    CHECK_MSG(resolve<W>(t, h, kMem, 0, r) == Status::revoked,                     // closed since
              "a closed handle resolved to the next object");
    u64 h2;
    REQUIRE(table_install<W>(t, kEp, 43, 1, kRightGrant, 99, h2) == Status::ok);
    CHECK_MSG(resolve<W>(t, h, 0, 0, r) != Status::ok, "a closed handle resolved to the next object");
    CHECK(table_close<W>(t, h, false, c) == Status::revoked);
    Resolved info{};
    CHECK(table_info<W>(t, h, info) == Status::revoked);
    table_release<W>(t);
    CHECK(g_frames.live.empty());
}

KTEST_CASE(objects, table_growth)
{
    CapTable t;
    REQUIRE(table_init<W>(t) == Status::ok);
    const std::size_t before = g_frames.allocs;
    std::vector<u64> hs;
    for (u32 i = 0; i < kTableSlots - 1; i++) {
        u64 h;
        if (table_install<W>(t, kMem, i + 1, 1, kRightGrant, i + 1, h) != Status::ok) break;
        hs.push_back(h);
    }
    CHECK(hs.size() == kTableSlots - 1);                     // 65 535 usable slots
    CHECK(t.leaves == kDirEntries);
    CHECK(g_frames.allocs - before == kDirEntries);          // one frame per leaf
    u64 h;
    CHECK(table_install<W>(t, kMem, 1, 1, 0, 0, h) == Status::limit);
    Resolved r{};
    CHECK(resolve<W>(t, hs.back(), kMem, 0, r) == Status::ok && r.index == kTableSlots - 1);
    for (u64 x : hs) {
        Resolved c;
        table_close<W>(t, x, false, c);
    }
    // Every slot's generation moved on by one: a reinstall gives generation 2 handles.
    bool all2 = true;
    for (u32 i = 0; i < 10; i++) {
        REQUIRE(table_install<W>(t, kMem, 1, 1, 0, 0, h) == Status::ok);
        all2 = all2 && handle_gen(h) == 2;
    }
    CHECK(all2);
    // FIFO: the slots come back in the order they were closed.
    CHECK(handle_slot(h) == 10);
    table_release<W>(t);
    CHECK(g_frames.live.empty());
}

KTEST_CASE(objects, table_no_memory)
{
    CapTable t;
    g_frames.fail_after = 0;
    CHECK(table_init<W>(t) == Status::no_memory);
    g_frames.fail_after = 1;                                 // the directory, then no leaf
    REQUIRE(table_init<W>(t) == Status::ok);
    u64 h;
    CHECK(table_install<W>(t, kMem, 1, 1, 0, 0, h) == Status::no_memory);
    g_frames.fail_after = -1;
    CHECK(table_install<W>(t, kMem, 1, 1, 0, 0, h) == Status::ok);
    table_release<W>(t);
}

KTEST_CASE(objects, slot_retirement)
{
    // With kSlotGenMax narrowed to 4, slot 1 serves generations 1-3 and is then retired.
    CapTable t;
    REQUIRE(table_init<NarrowWorld>(t) == Status::ok);
    u64 h;
    std::vector<u32> slots;
    for (int i = 0; i < 3; i++) {
        REQUIRE(table_install<NarrowWorld>(t, kMem, 1, 1, 0, 0, h) == Status::ok);
        CHECK(handle_slot(h) == 1 || i > 0);
        slots.push_back(handle_slot(h));
        Resolved c;
        // Close only slot 1's handles; other slots stay as they are.
        if (handle_slot(h) == 1) table_close<NarrowWorld>(t, h, false, c);
    }
    // Drive slot 1 to the limit: each install that lands on it is closed at once.
    for (int i = 0; i < 400; i++) {
        REQUIRE(table_install<NarrowWorld>(t, kMem, 1, 1, 0, 0, h) == Status::ok);
        Resolved c;
        if (handle_slot(h) == 1) {
            CHECK(handle_gen(h) < 4);
            table_close<NarrowWorld>(t, h, false, c);
        }
    }
    bool seen = false;
    for (int i = 0; i < 300; i++) {
        REQUIRE(table_install<NarrowWorld>(t, kMem, 1, 1, 0, 0, h) == Status::ok);
        seen = seen || handle_slot(h) == 1;
    }
    CHECK_MSG(!seen, "a retired slot was handed out again");
    table_release<NarrowWorld>(t);
}

KTEST_CASE(objects, seqlock)
{
    // One thread closes a handle and installs another object, which lands on the next free slot
    // (the FIFO cycles all 127 of the first leaf); another resolves the handles it saw. A resolve
    // gives the handle's own object or Revoked, never another object under an old handle: each
    // object's index is made from the slot and generation it was installed at.
    CapTable t;
    REQUIRE(table_init<W>(t) == Status::ok);
    auto object_for = [](u64 h) { return u32(handle_slot(h) * 100'000 + handle_gen(h)); };
    u64 h0;
    REQUIRE(table_install<W>(t, kMem, object_for(make_handle(1, 1)), 1, kRightGrant, 1, h0) == Status::ok);
    std::atomic<u64> current{h0};
    std::atomic<bool> stop{false};
    std::atomic<int> wrong{0};
    std::thread reader([&] {
        while (!stop.load(std::memory_order_relaxed)) {
            const u64 h = current.load(std::memory_order_acquire);
            Resolved r{};
            const Status s = resolve<W>(t, h, kMem, 0, r);
            if (s == Status::ok && r.index != object_for(h)) wrong++;
            if (s != Status::ok && s != Status::revoked) wrong++;
        }
    });
    int failed = 0;
    for (u32 i = 1; i < 20000; i++) {
        Resolved c;
        u64 h = current.load(std::memory_order_relaxed);
        if (table_close<W>(t, h, false, c) != Status::ok) failed++;
        // The next free slot and its generation, known before the install publishes them.
        const u32 s = t.free_head;
        const u64 next = make_handle(w0_gen(detail::slot_ptr<W>(t, s)->w0), s);
        if (table_install<W>(t, kMem, object_for(next), 1, kRightGrant, i, h) != Status::ok || h != next) failed++;
        current.store(h, std::memory_order_release);
    }
    stop = true;
    reader.join();
    CHECK(failed == 0);
    CHECK(wrong.load() == 0);
    table_release<W>(t);
}

KTEST_CASE(objects, arena_fifo)
{
    alignas(64) static unsigned char mem[64 * 32];
    std::memset(mem, 0, sizeof mem);
    ArenaDesc a{};
    a.kind = kMem;
    a.slot_bytes = 64;
    a.capacity = 32;
    a.reuse_delay = 4;
    a.base = reinterpret_cast<u64>(mem);
    std::vector<u32> got;
    for (int i = 0; i < 10; i++) got.push_back(arena_take<W>(a));
    CHECK(got.front() == 1 && got.back() == 10);                     // slot 0 never used
    CHECK(arena_header(a, 1)->state == kFreshState);
    // Free slot 3: not reused until 4 more are freed.
    arena_give<W>(a, 3);
    CHECK_MSG(arena_take<W>(a) == 11, "a freed slot was reused early");
    for (u32 i : {5u, 6u, 7u}) arena_give<W>(a, i);
    CHECK(arena_take<W>(a) == 12);                                   // 3 more freed: not yet
    arena_give<W>(a, 8);
    CHECK(arena_take<W>(a) == 3);                                    // 4 more freed: the oldest comes back
    CHECK(arena_take<W>(a) == 13);                                   // 5, 6, 7, 8 wait in turn
    // Never-used slots run out: freed slots are taken at once.
    while (a.hwm < a.capacity) arena_take<W>(a);
    CHECK(arena_take<W>(a) == 5 && arena_take<W>(a) == 6 && arena_take<W>(a) == 7 && arena_take<W>(a) == 8);
    CHECK(arena_take<W>(a) == 0);                                    // exhausted
    arena_retire<W>(a);
    CHECK(a.retired == 1);
}

KTEST_CASE(objects, koids)
{
    KoidSource src;
    KoidBlock a, b;
    std::set<u64> seen;
    for (int i = 0; i < 1000; i++) {
        seen.insert(next_koid<W>(src, a));
        seen.insert(next_koid<W>(src, b));
    }
    CHECK(seen.size() == 2000 && !seen.count(0));
    CHECK(src.next == 1 + 8 * u64{kKoidBlock});                      // 4 blocks each
}

KTEST_CASE(objects, profile)
{
    auto at = [](u64 gib, u32 devices) {
        ProfileInput in{};
        in.ram_bytes = gib << 30;
        in.devices = devices;
        in.cores = 8;
        return profile(in);
    };
    auto cap = [](const Profile& p, Kind k) { return p.capacity[arena_slot(k)]; };
    const Profile p2 = at(2, 200);
    CHECK(cap(p2, Kind::domain) == 512 && cap(p2, Kind::thread) == 3072);
    CHECK(cap(p2, Kind::memory) == 12'288 && cap(p2, Kind::badge) == 20'480);
    CHECK(cap(p2, Kind::sched_context) == 3072 && cap(p2, Kind::reply_token) == 3072);
    CHECK(cap(p2, Kind::lease) == 800 && cap(p2, Kind::registration) == 16 * 768);
    CHECK(p2.committed > (14u << 20) && p2.committed < (15u << 20));  // §3.9: 14.5 MiB
    const Profile p8 = at(8, 200), p16 = at(16, 200), p128 = at(128, 2000), p0 = at(0, 0);
    CHECK(cap(p8, Kind::thread) == 9216 && cap(p16, Kind::thread) == 17'408);
    CHECK(cap(p8, Kind::memory) == 36'864 && cap(p16, Kind::memory) == 69'632);
    CHECK(cap(p128, Kind::thread) == 65'536 && cap(p128, Kind::domain) == 16'384);   // clamped
    CHECK(cap(p128, Kind::lease) == 8000);
    CHECK(p0.gib == 1 && cap(p0, Kind::window) == 256);
    CHECK(p8.committed > (40u << 20) && p8.committed < (41u << 20));  // 40.4 MiB
    CHECK(p0.committed < (16u << 20));                               // Ath-07 §4's fixed-cost target
    // Whole frames: 3072 threads of 1 KiB fill frames already; 800 128-byte windows round to 800.
    for (u32 i = 0; i < kArenaCount; i++) CHECK((p2.capacity[i] * p2.slot_bytes[i]) % 4096 == 0);
    for (const Profile* p : {&p0, &p2, &p8, &p16, &p128}) {
        ProfileInput in{};
        in.ram_bytes = p->gib << 30;
        in.cores = 8;
        CHECK(check_profile(in, *p).check == ProfileCheck::ok);
    }
}

KTEST_CASE(objects, profile_overrides_and_checks)
{
    ProfileInput in{};
    in.ram_bytes = u64{2} << 30;
    in.cores = 8;
    CHECK(parse_arena_override("kaos.arena.memory=5000", in));
    CHECK(parse_arena_override("kaos.arena.memory=6000", in));        // a later word wins
    CHECK(!parse_arena_override("kaos.arena.nosuch=1", in));
    CHECK(!parse_arena_override("kaos.arena.memory=12x", in));
    CHECK(!parse_arena_override("kaos.vm=48", in));
    CHECK(in.n_overrides == 1);
    Profile p = profile(in);
    CHECK(p.capacity[arena_slot(Kind::memory)] == 6000);
    CHECK(check_profile(in, p).check == ProfileCheck::ok);

    // Each check fails on a crafted input (the controls).
    ProfileInput big = in;
    parse_arena_override("kaos.arena.badge=1000000", big);           // 122 MiB of badges on 2 GiB
    CHECK(check_profile(big, profile(big)).check == ProfileCheck::over_two_percent);
    ProfileInput huge{};
    huge.ram_bytes = u64{1} << 40;
    huge.cores = 8;
    parse_arena_override("kaos.arena.thread=2000000", huge);        // 2 GiB of threads: past the window
    const CheckResult cr = check_profile(huge, profile(huge));
    CHECK(cr.check == ProfileCheck::capacity_range && cr.kind == Kind::thread);
    ProfileInput tok = in;
    parse_arena_override("kaos.arena.reply_token=100", tok);
    CHECK(check_profile(tok, profile(tok)).check == ProfileCheck::reply_tokens);
    ProfileInput cores = in;
    cores.cores = 3641;                                              // 3641·16 + 7283 ≥ 65 536
    CHECK(check_profile(cores, profile(cores)).check == ProfileCheck::pin_headroom);
    cores.cores = 3640;
    CHECK(check_profile(cores, profile(cores)).check == ProfileCheck::ok);
    ProfileInput k = in;
    k.step_units = 0;
    CHECK(check_profile(k, profile(k)).check == ProfileCheck::no_step_units);
    CHECK(kstd::StrView(profile_check_name(ProfileCheck::over_two_percent)) == "ARENAS_OVER_2_PERCENT");
}
