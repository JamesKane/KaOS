// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// S2 (LLD-02.8 §8.2, `s2.*`): pins and the two-part destroy, the REAL code (lib/object), run by
// the checker. A port of Athanor's spikes/s2-pins/tests/PinModel.swift and PinTests.swift.
//
// One slot holds object A. [KaOS] Generations start at 1 (LLD-02.3 §3.1): A is generation 1,
// B 2, C 3. Threads:
//   T0 owner:  destroys the object, waits until part 2 has freed the slot, reuses it for the
//              next (B = 222, then C = 333 if `reuses` is 2).
//   T1 reader: a RESTARTABLE operation of steps (rule 3): each step pins the generation its
//              ticket names, reads, unpins. A step on a stale ticket must be refused; one that
//              pins must read THAT generation's contents.
//   T2 waiter: pins A, queues itself, unpins, and sleeps (rule 4); part 2 must wake it.
// Checked: a pinned reader sees its generation's contents, never poison (freed) nor another
// occupant's; no thread stranded; at the end the last object is intact, the generation is
// right and no pin leaked.

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "harness.hpp"
#include "kaos/check/checked_world.hpp"
#include "kaos/object/pins.hpp"
#include "locked_slot.hpp"

namespace {

using kaos::check::CheckedWorld;
using kaos::check::Model;
using kaos::check::Mutation;
using kaos::check::Region;
using kaos::check::Result;
using kaos::check::SCWorld;
using kaos::model::Case;
using kaos::model::Counted;
using kaos::model::Locked;
using kaos::object::PinFlaws;
using kaos::object::PinResult;
using kaos::object::pin_flaws_of;
using kaos::object::Slot;
using kaos::sync::Order;
using u64 = std::uint64_t;

constexpr std::array<u64, 3> kContents = {111, 222, 333};
constexpr u64 kFirstGen = 1;

u64 contents_of(u64 gen) { return kContents[static_cast<std::size_t>(gen - kFirstGen)]; }

struct Scenario {
    const char* name;
    bool locked = false;
    int reuses = 1;
    std::vector<u64> tickets = {1, 1};  // generations T1's steps pin, in order
    bool resume_by_index = false;       // rule 3's flaw: a step names the slot but not the generation
    bool waiter = true;
    bool retire = false;                // D8: the destroy reaches the maximum generation
    Mutation mutation{};
};

// A world with the pin flaws compiled in.
template <class Base, PinFlaws F>
struct Flawed : Base {
    static constexpr PinFlaws pin_flaws = F;
};

// Part 2 of the OBJECT (`scrub`): counts, and checks that it runs before the poison.
int scrub_count = 0;
template <class Base>
struct Scrubbing : Base {
    static void scrub(Slot* s) {
        if (Base::load(&s->data, Order::relaxed) == kaos::object::kPoison)
            kaos::check::expect(false, "scrub: the object's data was already poisoned");
        ++scrub_count;
    }
};
template <class W>
constexpr bool is_scrubbing = requires(Slot* s) { W::scrub(s); };

struct Probe {
    int pinned_reads = 0;
};

template <class W, class Slots>
Result check_pins(const Scenario& sc) {
    static constexpr PinFlaws F = pin_flaws_of<W>();
    auto mem = std::make_unique<Slot>();
    Slot* s = mem.get();
    Probe probe;

    auto read_pinned = [s, &probe](u64 gen) {
        u64 d = W::load(&s->data, Order::relaxed);
        ++probe.pinned_reads;
        if constexpr (is_scrubbing<W>) {
            if (scrub_count > static_cast<int>(gen - kFirstGen))
                kaos::check::expect(false, std::string("a pinned generation ") + std::to_string(gen) +
                                               " object was scrubbed: part 2 ran while a step still held it");
        }
        u64 want = contents_of(gen);
        if (d != want) {
            bool other = d == kContents[0] || d == kContents[1] || d == kContents[2];
            kaos::check::expect(false, d == kaos::object::kPoison
                                           ? std::string("use after free: a pinned object read as freed memory")
                                       : other ? std::string("pinned generation ") + std::to_string(gen) +
                                                     " read another occupant's contents (" + std::to_string(d) + ")"
                                               : std::string("pinned generation ") + std::to_string(gen) +
                                                     " read " + std::to_string(d));
        }
    };

    auto owner = [s, &sc] {
        if (sc.retire) {  // destroy once and stop: a retired slot is never reused
            Slots::destroy(*s);
            return;
        }
        for (int r = 0; r < sc.reuses; ++r) {
            std::int64_t freed = kaos::check::kernel_load(kaos::object::kSlotFree);
            Slots::destroy(*s);
            kaos::check::kernel_wait_above(kaos::object::kSlotFree, freed);  // part 2 has run
            u64 gen = Slots::create(*s, kContents[static_cast<std::size_t>(r + 1)]);
            if (gen != kFirstGen + static_cast<u64>(r) + 1)
                kaos::check::expect(false, "the new object has generation " + std::to_string(gen) + ", not " +
                                               std::to_string(kFirstGen + static_cast<u64>(r) + 1));
        }
    };

    auto reader = [s, &sc, read_pinned] {
        for (u64 ticket : sc.tickets) {
            // One step. No pin crosses the boundary between steps (rule 3).
            u64 gen = sc.resume_by_index ? F.generation(W::load(&s->state, Order::relaxed)) : ticket;
            if (Slots::try_pin(*s, gen) == PinResult::pinned) {
                // Pinning another generation means the step acts on the slot's next occupant.
                if (gen != ticket)
                    kaos::check::expect(false, "the step resumed on generation " + std::to_string(gen) +
                                                   ", but its ticket names " + std::to_string(ticket) +
                                                   ": it acted on the slot's next occupant");
                read_pinned(gen);
                Slots::unpin(*s);
            }
        }
    };

    auto waiter = [s, read_pinned] {
        std::int64_t seen = kaos::check::kernel_load(kaos::object::kWakeWaiters);
        if (Slots::try_pin(*s, kFirstGen) != PinResult::pinned) return;  // already gone
        read_pinned(kFirstGen);
        W::fetch_add(&s->waiters, 1, Order::relaxed);  // queued, while pinned
        Slots::unpin(*s);                              // no pin crosses a block (rule 4)
        kaos::check::kernel_wait_above(kaos::object::kWakeWaiters, seen);
    };

    Model m;
    m.name = sc.name;
    m.regions.push_back(Region{{reinterpret_cast<std::byte*>(s), sizeof(Slot)}, -1, false, "slot"});
    m.counters = 2;
    m.reset = [s, &probe] {
        probe.pinned_reads = 0;
        scrub_count = 0;
        s->state = kFirstGen * F.gen_one();  // generation 1, alive, no pins
        s->data = kContents[0];
    };
    m.threads = {owner, reader};
    if (sc.waiter) m.threads.push_back(waiter);
    const u64 last_gen = kFirstGen + static_cast<u64>(sc.reuses);
    m.final = [s, &sc, last_gen](std::span<const bool> done, std::span<const std::int64_t>) -> std::optional<std::string> {
        static const char* who[] = {"T0 owner (slot never freed: leaked)", "T1 reader", "T2 waiter (stranded)"};
        std::string stranded;
        for (std::size_t i = 0; i < done.size(); ++i)
            if (!done[i]) stranded += (stranded.empty() ? "" : ", ") + std::string(who[i]);
        if (!stranded.empty()) return "stranded: " + stranded;
        u64 data = kaos::check::peek(&s->data), state = kaos::check::peek(&s->state);
        u64 free = kaos::check::peek(&s->free);
        if (sc.retire) {
            if (free != 0) return std::string("a slot at its maximum generation was freed for reuse (it must be retired)");
            if ((state & F.pin_mask()) != 0) return "state " + std::to_string(state) + ": a pin leaked";
            if ((state & F.dead()) == 0 || F.generation(state) != F.generation_max)
                return "state " + std::to_string(state) + ": not left dead at generation " + std::to_string(F.generation_max);
            return std::nullopt;
        }
        if constexpr (is_scrubbing<W>) {
            if (scrub_count != sc.reuses)
                return "part 2 of the object ran " + std::to_string(scrub_count) + " times for " +
                       std::to_string(sc.reuses) + " deaths";
        }
        if (data != contents_of(last_gen))
            return "the new object's contents are " + std::to_string(data) + ", not " + std::to_string(contents_of(last_gen));
        if ((state & (F.dead() | F.pin_mask())) != 0) return "state " + std::to_string(state) + ": a pin leaked or the dead mark is up";
        if (F.generation(state) != last_gen)
            return "generation " + std::to_string(F.generation(state)) + ", not " + std::to_string(last_gen);
        if (free != 0) return std::string("slot still marked free after reuse");
        return std::nullopt;
    };
    m.mutation = sc.mutation;
    return kaos::check::check(m);
}

// Two pinners try a slot whose pin count is already at the limit (`preload` pins held by others
// who never let go). The guard must refuse both, give every count back and leave the word as it
// was: no pin granted, no carry into dead.
template <class W>
Result check_overflow() {
    static constexpr PinFlaws F = pin_flaws_of<W>();
    static constexpr u64 preload = kFirstGen * F.gen_one() + F.pin_limit();
    auto mem = std::make_unique<Slot>();
    Slot* s = mem.get();
    Probe probe;
    auto pinner = [s, &probe] {
        if (kaos::object::try_pin<W>(*s, kFirstGen) == PinResult::pinned) {
            ++probe.pinned_reads;
            kaos::object::unpin<W>(*s);
        }
    };
    // Another core looking at the word while the pinners are between their add and their undo:
    // nothing destroyed this object, so dead must never be up.
    auto observer = [s] {
        u64 seen = W::load(&s->state, Order::acquire);
        if ((seen & F.dead()) != 0)
            kaos::check::expect(false, "state " + std::to_string(seen) + ": a carry out of the pin field set the dead mark on a live object");
    };
    Model m;
    m.name = "pin overflow";
    m.regions.push_back(Region{{reinterpret_cast<std::byte*>(s), sizeof(Slot)}, -1, false, "slot"});
    m.counters = 2;
    m.reset = [s, &probe] { probe.pinned_reads = 0; s->state = preload; };
    m.threads = {pinner, pinner, observer};
    m.final = [s, &probe](std::span<const bool> done, std::span<const std::int64_t>) -> std::optional<std::string> {
        for (bool d : done)
            if (!d) return std::string("stranded");
        u64 state = kaos::check::peek(&s->state);
        if (probe.pinned_reads != 0)
            return std::to_string(probe.pinned_reads) + " pin(s) were granted above the limit " + std::to_string(F.pin_limit());
        if (state != preload) return "state " + std::to_string(state) + ", not " + std::to_string(preload) + ": a count was lost or carried into the dead mark";
        return std::nullopt;
    };
    return kaos::check::check(m);
}

template <class Base, PinFlaws F = PinFlaws{}>
using C = Counted<Flawed<Base, F>>;
template <class Base, PinFlaws F = PinFlaws{}, bool Uncounted = false>
using L = Locked<Flawed<Base, F>, Uncounted>;

template <PinFlaws F, bool Locked_ = false, class Base = SCWorld>
Result sc_pins(const Scenario& s) {
    if constexpr (Locked_)
        return check_pins<Flawed<Base, F>, L<Base, F>>(s);
    else
        return check_pins<Flawed<Base, F>, C<Base, F>>(s);
}

constexpr PinFlaws kSound{};
constexpr PinFlaws kCheckThenCount{.check_then_count = true};
constexpr PinFlaws kFreeIgnoringPins{.free_ignoring_pins = true};
constexpr PinFlaws kDrainInPart1{.drain_in_part1 = true};
constexpr PinFlaws kScrubInPart1{.scrub_in_part1 = true};
constexpr PinFlaws kSkipPart2{.skip_part2_on_last_unpin = true};
constexpr PinFlaws kPlainClaim{.plain_claim_flag = true};
constexpr PinFlaws kEqualityClaim{.equality_claim = true};
// D8 with generation_max = 2: A (generation 1) dies into 2, the maximum, and is retired.
constexpr PinFlaws kRetiresAtTwo{.generation_max = 2};
constexpr PinFlaws kWrapsAtTwo{.never_retire = true, .generation_max = 2};
// D8's pin field narrowed to 2 bits (pins 0 to 3): with two pinners and a headroom of 2, a pin
// is refused at 1 held, and the field never reaches its end while both have added.
constexpr PinFlaws kNarrow{.pin_bits = 2, .pin_headroom = 2};
constexpr PinFlaws kNarrowNoGuard{.no_pin_guard = true, .pin_bits = 2, .pin_headroom = 2};
constexpr PinFlaws kNarrowShortHeadroom{.pin_bits = 2, .pin_headroom = 1};

Scenario two_deaths(const char* name) {
    return {.name = name, .reuses = 2, .tickets = {1, 2, 3}, .waiter = false};
}
Mutation relax_rel(std::uint8_t t) { Mutation m; m.relax_releases = t; return m; }
Mutation relax_acq(std::uint8_t t) { Mutation m; m.relax_acquires = t; return m; }
// Q14's late reader: pins the REUSED slot (B), so create's release and the pin's acquire matter.
Scenario late_reader(const char* name, Mutation mu = {}) {
    return {.name = name, .tickets = {2, 2}, .waiter = false, .mutation = mu};
}

using E = Case::Expect;

const Case cases[] = {
    {"s2.counted", E::pass, [] { return sc_pins<kSound>({.name = "s2.counted"}); }, nullptr, true},
    {"s2.locked", E::pass, [] { return sc_pins<kSound, true>({.name = "s2.locked", .locked = true}); }, nullptr, true},
    // Deliberate flaws: each MUST be caught, for the reason it should be.
    {"s2.counted.flaw.check-then-count", E::flaw, [] { return sc_pins<kCheckThenCount>({.name = "cbp"}); }, "pinned"},
    {"s2.counted.flaw.free-ignoring-pins", E::flaw, [] { return sc_pins<kFreeIgnoringPins>({.name = "fak"}); }, "pinned"},
    {"s2.locked.flaw.free-ignoring-pins", E::flaw, [] { return sc_pins<kFreeIgnoringPins, true>({.name = "fakl"}); }, "pinned"},
    {"s2.locked.flaw.uncounted-pins", E::flaw, [] {
         return check_pins<Flawed<SCWorld, kSound>, L<SCWorld, kSound, true>>({.name = "up"});
     }, "pinned"},
    {"s2.counted.flaw.drain-in-part1", E::flaw, [] { return sc_pins<kDrainInPart1>({.name = "dak"}); }, "stranded"},
    {"s2.locked.flaw.drain-in-part1", E::flaw, [] { return sc_pins<kDrainInPart1, true>({.name = "dakl"}); }, "stranded"},
    {"s2.counted.flaw.skip-part2-on-last-unpin", E::flaw, [] { return sc_pins<kSkipPart2>({.name = "leak"}); }, "leaked"},
    {"s2.counted.flaw.plain-claim-flag", E::flaw, [] { return sc_pins<kPlainClaim>({.name = "uc"}); }, "new object's contents"},
    {"s2.counted.flaw.resume-by-index", E::flaw, [] {
         return sc_pins<kSound>({.name = "rbi", .tickets = {1}, .resume_by_index = true});
     }, "ticket names"},
    {"s2.locked.flaw.resume-by-index", E::flaw, [] {
         return sc_pins<kSound, true>({.name = "rbil", .tickets = {1}, .resume_by_index = true});
     }, "ticket names"},
    // D8.
    {"s2.d8-retire.counted", E::pass, [] {
         return sc_pins<kRetiresAtTwo>({.name = "retire counted", .reuses = 0, .tickets = {1, 2}, .retire = true});
     }, nullptr, true},
    {"s2.d8-retire.locked", E::pass, [] {
         return sc_pins<kRetiresAtTwo, true>({.name = "retire locked", .reuses = 0, .tickets = {1, 2}, .retire = true});
     }, nullptr, true},
    {"s2.d8-retire.flaw.never-retire", E::flaw, [] {
         return sc_pins<kWrapsAtTwo>({.name = "wrap", .reuses = 0, .tickets = {1, 2}, .retire = true});
     }, "was freed for reuse"},
    {"s2.d8-overflow", E::pass, [] { return check_overflow<Flawed<SCWorld, kNarrow>>(); }, nullptr, true},
    {"s2.d8-overflow.flaw.no-pin-guard", E::flaw, [] { return check_overflow<Flawed<SCWorld, kNarrowNoGuard>>(); }, "granted above the limit"},
    {"s2.d8-overflow.flaw.short-headroom", E::flaw, [] { return check_overflow<Flawed<SCWorld, kNarrowShortHeadroom>>(); }, "set the dead mark on a live object"},
    // Breadth: a second death of the same slot (the tag must differ each time).
    {"s2.two-deaths", E::pass, [] { return sc_pins<kSound>(two_deaths("s2.two-deaths")); }, nullptr, true},
    {"s2.two-deaths.locked", E::pass, [] {
         Scenario s = two_deaths("s2.two-deaths.locked");
         s.locked = true;
         return sc_pins<kSound, true>(s);
     }, nullptr, true},
    {"s2.two-deaths.flaw.equality-claim", E::flaw, [] { return sc_pins<kEqualityClaim>(two_deaths("2d-eq")); }, "pinned"},
    {"s2.two-deaths.flaw.plain-claim-flag", E::flaw, [] { return sc_pins<kPlainClaim>(two_deaths("2d-uc")); }, "pinned"},
    // The object's own part 2 (scrub): once per death, after the last pin.
    {"s2.scrub", E::pass, [] {
         return check_pins<Flawed<Scrubbing<SCWorld>, kSound>, C<Scrubbing<SCWorld>, kSound>>(
             {.name = "s2.scrub", .tickets = {1}, .waiter = false});
     }, nullptr, true},
    {"s2.scrub.flaw.scrub-in-part1", E::flaw, [] {
         return check_pins<Flawed<Scrubbing<SCWorld>, kScrubInPart1>, C<Scrubbing<SCWorld>, kScrubInPart1>>(
             {.name = "scrub-at-kill", .tickets = {1}, .waiter = false});
     }, "scrub"},
    // Q14: the orders the code names, held to them.
    {"s2.weak.reader-of-reused", E::pass, [] { return sc_pins<kSound, false, CheckedWorld>(late_reader("s2.weak.reader-of-reused")); }, nullptr, true},
    {"s2.weak.counted", E::pass, [] { return sc_pins<kSound, false, CheckedWorld>({.name = "s2.weak.counted"}); }, nullptr, true},
    {"s2.weak.locked", E::pass, [] { return sc_pins<kSound, true, CheckedWorld>({.name = "s2.weak.locked", .locked = true}); }, nullptr, true},
    {"s2.weak.two-deaths", E::pass, [] { return sc_pins<kSound, false, CheckedWorld>(two_deaths("s2.weak.two-deaths")); }, nullptr, true},
    {"s2.weak.flaw.relaxed-create", E::flaw, [] {
         return sc_pins<kSound, false, CheckedWorld>(late_reader("weak relaxed create", relax_rel(1)));
     }, "pinned"},
    {"s2.weak.flaw.relaxed-pin-acquire", E::flaw, [] {
         return sc_pins<kSound, false, CheckedWorld>(late_reader("weak relaxed pin acquire", relax_acq(2)));
     }, "pinned"},
    // KNOWN GAP (the S1 gap again): the reader's unpin release orders its load of the contents
    // before part 2's poison: load-before-store, which a model without load buffering cannot break.
    {"s2.gap.relaxed-unpin-release", E::gap, [] {
         return sc_pins<kSound, false, CheckedWorld>({.name = "weak gap", .waiter = false, .mutation = relax_rel(2)});
     }},
};

}  // namespace

int main(int argc, char** argv) { return kaos::model::run_cases(argc, argv, cases); }
