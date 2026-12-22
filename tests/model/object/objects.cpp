// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-02.3 §8.2's scenarios on the kernel's own object code (lib/object/kernel.hpp and
// handle_table.hpp) at the production layout: 16 pin bits, 47 generation bits, the 64-byte
// header in an arena slot, handles in a two-level table (LLD-02.8 §8.2 `s2.*` and
// `obj.handle-table`). s2.cpp keeps the port of Athanor's spike over pins.hpp; here the same
// scenarios, and the new ones, run the code the kernel runs.
//
//   obj.o1.*  S2's base: the owner closes A with DESTROY and creates B in the slot; a reader
//             takes restartable steps by generation; a waiter queues while pinned and sleeps.
//   obj.o2.*  Two deaths of one slot (A, B, C); the reader tries every generation.
//   obj.o3.*  D8: the slot retired at the maximum generation; pins refused at the limit.
//   obj.o4.*  The orders the code names (the weak model), with S2's two flaws and its gap.
//   obj.o5.*  The last reference against add_ref (revival), and a write under a reference.
//   obj.o6.*  Three destroyers of one incarnation, two reuses, and a late destroyer.
//   obj.o7.*  The table seqlock: a lookup racing a close and a reinstall of its slot.
//   obj.o8.*  A close of a handle whose incarnation died and whose slot holds the next.
//   obj.o10.* A teardown of three steps: the requester helps while the reclaim thread runs.
//   obj.handle-table  lookup, cap_copy and cap_close on one table slot with reuse.
//
// Plain fields (the arena's and the table's free lists) are touched only under their locks,
// whose words are the model's; the words the code reads and writes through the world are in
// the model's regions. Every scenario's flaws are compiled in through the world (flaws.hpp).
#include "harness.hpp"
#include "kaos/check/checked_world.hpp"
#include "kaos/object/kernel.hpp"
#include "kaos/object/pins.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace {

namespace ko = kaos::object;
using kaos::check::CheckedWorld;
using kaos::check::Model;
using kaos::check::Mutation;
using kaos::check::Region;
using kaos::check::Result;
using kaos::check::SCWorld;
using kaos::model::Case;
using kaos::sync::Order;
using ko::ArenaDesc;
using ko::CapTable;
using ko::LifeFlaws;
using ko::ObjectHeader;
using ko::PinFlaws;
using ko::PinResult;
using ko::Status;
using ko::TableFlaws;
using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

constexpr std::array<u64, 4> kContents = {111, 222, 333, 444};
constexpr u64 kUsed = 999; // what a reference holder writes (O-5)
constexpr u8 kKind = u8(ko::Kind::signal);
constexpr u32 kAll = ko::kRightGrant | ko::kRightDestroy | ko::kRightInspect | ko::kRightManage;
constexpr u32 kSlotBytes = 128;
constexpr u32 kArenaSlots = 4; // slot 0 is never issued
constexpr u64 kFirstKoid = 1;  // `reset`'s object: the first of the first koid block

u64 contents_of(u64 gen)
{
	return kContents[static_cast<std::size_t>(gen - 1)];
}

// ---- the world -------------------------------------------------------------------------------

// The table's frames: a directory and one leaf, outside the model's regions but for the leaf's
// first slots (`Fx::regions`). `reset` builds the table, so no frame is taken in a run.
alignas(4096) std::array<std::array<std::byte, 4096>, 2> g_frames{};
std::size_t g_frames_used = 0;

template <class Base, PinFlaws P = PinFlaws{}, LifeFlaws L = LifeFlaws{},
          TableFlaws T = TableFlaws{}, u64 Limit = kaos::check::kDefaultPinLimit>
struct OW : Base {
	static constexpr PinFlaws pin_flaws = P;
	static constexpr LifeFlaws life_flaws = L;
	static constexpr TableFlaws table_flaws = T;
	static u64 pin_limit() { return Limit; }
	static u64 table_frame_alloc()
	{
		if (g_frames_used == g_frames.size()) {
			return 0;
		}
		auto& f = g_frames[g_frames_used++];
		std::memset(f.data(), 0, f.size());
		return reinterpret_cast<u64>(f.data());
	}
	static void* table_frame(u64 f) { return reinterpret_cast<void*>(f); }
	static void table_frame_free(u64) {}
};

// What the kind hooks saw in this execution (threads run one at a time, so plain counters do).
struct Obs {
	int kills = 0, scrubs = 0, units = 0;
	std::vector<u64> killed; // each death's koid, in order
	u64 teardown_seen = 0;   // the body's data when part 2 tore the object down
	bool b_holds = false;    // O-5: B holds a reference it took
	bool in_step = false;    // O-10: a teardown step is running
	std::string violation;
};
Obs g_obs;
u64 g_units = 0; // O-10: the teardown's steps; 0: it is small

struct Body {
	u64 data;
	u64 waiters;
	u32 side;
	u32 pad;
};
static_assert(ko::kHeaderBytes + sizeof(Body) <= kSlotBytes);

Body& body(ObjectHeader& o)
{
	return *reinterpret_cast<Body*>(&o + 1);
}

// The kind table: one kind, no counted right. Its teardown drains the waiters (§4.7's part 2);
// with S2's drain_in_part1 the kind drains them at the kill instead.
template <class W> struct Kinds {
	static u32 counted_right(u8) { return 0; }
	static u32* side(ObjectHeader& o) { return &body(o).side; }
	static void on_side_zero(ObjectHeader&) {}
	static void drain(ObjectHeader& o)
	{
		if (W::exchange(&body(o).waiters, 0, Order::acq_rel) != 0) {
			W::signal(ko::kWakeWaiters);
		}
	}
	static void on_kill(ObjectHeader& o)
	{
		if (g_obs.b_holds && g_obs.violation.empty()) {
			g_obs.violation = "the object died while B held B's reference (a revival)";
		}
		++g_obs.kills;
		g_obs.killed.push_back(W::load(&o.koid, Order::relaxed));
		if constexpr (ko::pin_flaws_of<W>().drain_in_part1) {
			drain(o);
		}
	}
	static bool teardown_small(ObjectHeader&) { return g_units == 0; }
	static bool teardown_step(ObjectHeader& o)
	{
		if (g_units != 0) {
			if (g_obs.in_step || g_obs.scrubs != 0) {
				kaos::check::expect(false, "two at one teardown");
			}
			g_obs.in_step = true;
			const u64 at = W::load(&o.cursor, Order::relaxed) + 1;
			W::store(&o.cursor, at, Order::relaxed);
			g_obs.in_step = false;
			++g_obs.units;
			return at >= g_units;
		}
		g_obs.teardown_seen = W::load(&body(o).data, Order::relaxed);
		if constexpr (!ko::pin_flaws_of<W>().drain_in_part1) {
			drain(o);
		}
		return true;
	}
	static void scrub(ObjectHeader& o)
	{
		if (W::load(&body(o).data, Order::relaxed) == ko::kPoison) {
			kaos::check::expect(false, "scrub: the object's data was already poisoned");
		}
		++g_obs.scrubs;
		W::store(&body(o).data, ko::kPoison, Order::relaxed);
	}
	static ko::CapTable* domain_table(ObjectHeader&) { return nullptr; }
	static bool domain_live(ObjectHeader&) { return false; }
	static Status charge(ObjectHeader&, u32) { return Status::ok; }
	static void uncharge(ObjectHeader&, u32) {}
};

// ---- the fixture -----------------------------------------------------------------------------

template <class W> struct Fx {
	alignas(64) std::array<std::byte, kArenaSlots * kSlotBytes> slots{};
	ArenaDesc arena{};
	CapTable t{};
	ko::ReclaimQueue rq{};
	ko::Kernel<W, Kinds<W>> k{};
	std::array<ko::KoidBlock, 4> kb{};
	u64 h0 = 0; // the first object's handle

	// The arena's slot i, from its storage: valid before `reset` sets the arena's base.
	ObjectHeader& slot(u32 i)
	{
		return *reinterpret_cast<ObjectHeader*>(slots.data() + std::size_t{i} * kSlotBytes);
	}

	void regions(Model& m)
	{
		auto span = [](void* p, std::size_t n) {
			return std::span<std::byte>(static_cast<std::byte*>(p), n);
		};
		m.regions.push_back(Region{span(slots.data(), slots.size()), -1, false, "arena"});
		m.regions.push_back(Region{span(&arena.lock, 8), -1, false, "arena.lock"});
		m.regions.push_back(Region{span(&t.lock, 8), -1, false, "table.lock"});
		m.regions.push_back(Region{span(&k.koids.next, 8), -1, false, "koids"});
		m.regions.push_back(Region{span(&rq.lock, 8), -1, false, "reclaim.lock"});
		m.regions.push_back(
		    Region{span(g_frames[1].data(), 8 * ko::kTableSlotBytes), -1, false, "table.slots"});
	}

	// Rebuilds everything outside the threads, then creates the first object (generation 1,
	// contents 111) with a handle carrying `rights`.
	void reset(u32 rights = kAll, u64 first_contents = kContents[0])
	{
		g_obs = Obs{};
		g_units = 0;
		g_frames_used = 0;
		std::memset(slots.data(), 0, slots.size());
		arena = ArenaDesc{};
		arena.kind = kKind;
		arena.slot_bytes = kSlotBytes;
		arena.capacity = kArenaSlots;
		arena.reuse_delay = 0; // a freed slot comes straight back: the reuse is the scenario
		arena.base = reinterpret_cast<u64>(slots.data());
		k.koids = ko::KoidSource{};
		rq = ko::ReclaimQueue{};
		kb = {};
		k.arenas[kKind] = &arena;
		k.reclaim = &rq;
		k.cores = 1;
		(void)ko::table_init<W>(t);
		h0 = 0;
		if (create(first_contents, rights, kb[3], h0) != Status::ok) {
			std::fputs("objects: the first create failed\n", stderr);
			std::abort();
		}
	}

	Status create(u64 contents, u32 rights, ko::KoidBlock& b, u64& h)
	{
		return k.create(
		    kKind, 0,
		    [contents](ObjectHeader& o) {
			    W::store(&body(o).data, contents, Order::relaxed);
			    W::store(&body(o).waiters, 0, Order::relaxed);
		    },
		    rights, t, b, h);
	}

	// Only the slot the next install takes is free: a close's slot is the reinstall's (O-7).
	void trim_free_list()
	{
		t.free_head = 0;
		t.free_tail = 0;
	}
};

template <class W> std::string read_check(Fx<W>& f, u32 index, u64 gen)
{
	const u64 d = W::load(&body(f.slot(index)).data, Order::relaxed);
	if (g_obs.scrubs > static_cast<int>(gen - 1)) {
		return "a pinned generation " + std::to_string(gen) +
		       " object was scrubbed: part 2 ran while a step still held it";
	}
	if (d == contents_of(gen)) {
		return {};
	}
	if (d == ko::kPoison) {
		return "use after free: a pinned object read as freed memory";
	}
	return "pinned generation " + std::to_string(gen) + " read " + std::to_string(d);
}

std::optional<std::string> all_done(std::span<const bool> done, const char* const* who)
{
	std::string stranded;
	for (std::size_t i = 0; i < done.size(); ++i) {
		if (!done[i]) {
			stranded += (stranded.empty() ? "" : ", ") + std::string(who[i]);
		}
	}
	if (!stranded.empty()) {
		return "stranded: " + stranded;
	}
	if (!g_obs.violation.empty()) {
		return g_obs.violation;
	}
	return std::nullopt;
}

// ---- O-1, O-2, O-4: S2 on the kernel's code --------------------------------------------------

// A scenario's own preemption bound (LLD-02.8 §5.4): a flaw's search, or a pass case's full
// run where the unbounded search does not end in a nightly's time. `--bound` overrides it.
using Bound = std::optional<std::uint8_t>;

struct S2 {
	const char* name;
	int reuses = 1;
	std::vector<u64> tickets = {1, 1};
	bool resume_by_index = false;
	bool waiter = true;
	Mutation mutation{};
	Bound bound{};
};

template <class W> Result s2(const S2& sc)
{
	auto f = std::make_unique<Fx<W>>();
	Fx<W>* fx = f.get();
	ObjectHeader* o = &fx->slot(1);

	auto owner = [fx, o, &sc] {
		u64 h = fx->h0;
		for (int r = 0; r < sc.reuses; ++r) {
			const std::int64_t freed = kaos::check::kernel_load(ko::kSlotFree);
			if (fx->k.cap_close(fx->t, h, true) != Status::ok) {
				kaos::check::expect(false, "the owner's close with DESTROY failed");
			}
			kaos::check::kernel_wait_above(ko::kSlotFree, freed); // part 2 has run
			const u64 want = u64(r) + 2;
			if (fx->create(contents_of(want), kAll, fx->kb[0], h) != Status::ok) {
				kaos::check::expect(false, "the owner's create failed");
			}
			const u64 gen = ko::generation(W::load(&o->state, Order::relaxed));
			if (gen != want) {
				kaos::check::expect(false, "the new object has generation " + std::to_string(gen) +
				                               ", not " + std::to_string(want));
			}
		}
	};
	auto reader = [fx, o, &sc] {
		for (u64 ticket : sc.tickets) { // one step each; no pin crosses a step
			const u64 gen =
			    sc.resume_by_index ? ko::generation(W::load(&o->state, Order::relaxed)) : ticket;
			if (fx->k.try_pin(*o, gen) != PinResult::pinned) {
				continue;
			}
			if (gen != ticket) {
				kaos::check::expect(false, "the step resumed on generation " + std::to_string(gen) +
				                               ", but its ticket names " + std::to_string(ticket) +
				                               ": it acted on the slot's next occupant");
			}
			if (std::string e = read_check(*fx, 1, gen); !e.empty()) {
				kaos::check::expect(false, e);
			}
			fx->k.unpin(*o);
		}
	};
	auto waiter = [fx, o] {
		const std::int64_t seen = kaos::check::kernel_load(ko::kWakeWaiters);
		if (fx->k.try_pin(*o, 1) != PinResult::pinned) {
			return; // already gone
		}
		if (std::string e = read_check(*fx, 1, 1); !e.empty()) {
			kaos::check::expect(false, e);
		}
		W::fetch_add(&body(*o).waiters, 1, Order::relaxed); // queued while pinned
		fx->k.unpin(*o);                                    // no pin crosses a block
		kaos::check::kernel_wait_above(ko::kWakeWaiters, seen);
	};

	Model m;
	m.name = sc.name;
	fx->regions(m);
	m.counters = 3;
	m.reset = [fx] { fx->reset(); };
	m.threads = {owner, reader};
	if (sc.waiter) {
		m.threads.push_back(waiter);
	}
	const u64 last = u64(sc.reuses) + 1;
	m.final = [o, last, &sc](std::span<const bool> done,
	                         std::span<const std::int64_t>) -> std::optional<std::string> {
		static const char* who[] = {"T0 owner (slot never freed: leaked)", "T1 reader",
		                            "T2 waiter (stranded)"};
		if (auto e = all_done(done, who)) {
			return e;
		}
		const u64 state = kaos::check::peek(&o->state);
		const u64 data = kaos::check::peek(&body(*o).data);
		if (g_obs.scrubs != sc.reuses) {
			return "part 2 of the object ran " + std::to_string(g_obs.scrubs) + " times for " +
			       std::to_string(sc.reuses) + " deaths";
		}
		if (data != contents_of(last)) {
			return "the new object's contents are " + std::to_string(data) + ", not " +
			       std::to_string(contents_of(last));
		}
		if ((state & (ko::kDead | ko::kPinMask)) != 0) {
			return "state " + std::to_string(state) + ": a pin leaked or the dead mark is up";
		}
		if (ko::generation(state) != last) {
			return "generation " + std::to_string(ko::generation(state)) + ", not " +
			       std::to_string(last);
		}
		return std::nullopt;
	};
	m.mutation = sc.mutation;
	m.preemption_bound = sc.bound;
	return kaos::check::check(m);
}

// ---- O-3: D8 ---------------------------------------------------------------------------------

// The slot dies into the maximum generation: it is retired, never given back.
template <class W> Result d8_retire(Bound bound = {})
{
	auto f = std::make_unique<Fx<W>>();
	Fx<W>* fx = f.get();
	ObjectHeader* o = &fx->slot(1);
	Model m;
	m.name = "obj.o3.retire";
	fx->regions(m);
	m.counters = 3;
	m.reset = [fx] { fx->reset(); };
	m.threads = {
	    [fx] { (void)fx->k.cap_close(fx->t, fx->h0, true); },
	    [fx, o] {
		    for (u64 g : {1, 2}) {
			    if (fx->k.try_pin(*o, g) == PinResult::pinned) {
				    if (std::string e = read_check(*fx, 1, g); !e.empty()) {
					    kaos::check::expect(false, e);
				    }
				    fx->k.unpin(*o);
			    }
		    }
	    },
	};
	m.final = [fx, o](std::span<const bool> done,
	                  std::span<const std::int64_t>) -> std::optional<std::string> {
		static const char* who[] = {"T0 owner", "T1 reader"};
		if (auto e = all_done(done, who)) {
			return e;
		}
		if (fx->arena.free_count != 0) {
			return std::string("a slot at its maximum generation was freed for reuse");
		}
		if (fx->arena.retired != 1) {
			return std::string("the slot was not retired");
		}
		const u64 state = kaos::check::peek(&o->state);
		if ((state & ko::kPinMask) != 0 || (state & ko::kDead) == 0 || ko::generation(state) != 2) {
			return "state " + std::to_string(state) + ": not left dead at generation 2, unpinned";
		}
		return std::nullopt;
	};
	m.preemption_bound = bound;
	return kaos::check::check(m);
}

// Two pinners at a pin count already at the world's limit (pins held by others, never let go)
// and an observer: both refused, the word unchanged, dead never set by a carry.
template <class W> Result d8_overflow(Bound bound = {})
{
	auto f = std::make_unique<Fx<W>>();
	Fx<W>* fx = f.get();
	ObjectHeader* o = &fx->slot(1);
	static u64 preload = 0;
	static int granted = 0;
	Model m;
	m.name = "obj.o3.overflow";
	fx->regions(m);
	m.counters = 3;
	m.reset = [fx, o] {
		fx->reset();
		preload = o->state + W::pin_limit(); // generation 1, alive, the limit's pins
		o->state = preload;
		granted = 0;
	};
	auto pinner = [fx, o] {
		if (fx->k.try_pin(*o, 1) == PinResult::pinned) {
			++granted;
			fx->k.unpin(*o);
		}
	};
	m.threads = {
	    pinner,
	    pinner,
	    [o] {
		    const u64 seen = W::load(&o->state, Order::acquire);
		    if ((seen & ko::kDead) != 0) {
			    kaos::check::expect(
			        false, "state " + std::to_string(seen) +
			                   ": a carry out of the pin field set the dead mark on a live object");
		    }
	    },
	};
	m.final = [o](std::span<const bool> done,
	              std::span<const std::int64_t>) -> std::optional<std::string> {
		static const char* who[] = {"T0", "T1", "T2"};
		if (auto e = all_done(done, who)) {
			return e;
		}
		if (granted != 0) {
			return std::to_string(granted) + " pin(s) were granted above the limit";
		}
		if (kaos::check::peek(&o->state) != preload) {
			return std::string("a count was lost or carried into the dead mark");
		}
		return std::nullopt;
	};
	m.preemption_bound = bound;
	return kaos::check::check(m);
}

// ---- O-5: the last reference against add_ref -------------------------------------------------

// A closes the only handle (the last reference); B, by the same handle, pins and takes a
// reference, writes the body under it, and releases it. Exactly one death; if B's reference
// was granted, the death comes after B's release and its teardown sees B's write.
template <class W> Result o5(const char* name, Bound bound = {})
{
	auto f = std::make_unique<Fx<W>>();
	Fx<W>* fx = f.get();
	ObjectHeader* o = &fx->slot(1);
	static bool b_ok = false;
	Model m;
	m.name = name;
	fx->regions(m);
	m.counters = 3;
	m.reset = [fx] {
		fx->reset();
		b_ok = false;
	};
	m.threads = {
	    [fx] { (void)fx->k.cap_close(fx->t, fx->h0, false); },
	    [fx, o] {
		    typename ko::Kernel<W, Kinds<W>>::Pinned p;
		    if (fx->k.lookup(fx->t, fx->h0, kKind, 0, p) != Status::ok) {
			    return;
		    }
		    const Status s = fx->k.add_ref(*o);
		    const u64 gen = p.gen;
		    p.reset(); // the reference alone keeps the incarnation from here
		    if (s != Status::ok) {
			    return;
		    }
		    b_ok = true;
		    g_obs.b_holds = true;
		    W::store(&body(*o).data, kUsed, Order::relaxed);
		    g_obs.b_holds = false;
		    fx->k.release_ref(*o, gen);
	    },
	};
	m.final = [fx](std::span<const bool> done,
	               std::span<const std::int64_t>) -> std::optional<std::string> {
		static const char* who[] = {"T0 A", "T1 B"};
		if (auto e = all_done(done, who)) {
			return e;
		}
		if (g_obs.kills != 1 || g_obs.scrubs != 1) {
			return std::to_string(g_obs.kills) + " deaths and " + std::to_string(g_obs.scrubs) +
			       " teardowns, not one each";
		}
		if (b_ok && g_obs.teardown_seen != kUsed) {
			return "the teardown read " + std::to_string(g_obs.teardown_seen) +
			       ", not the write made under B's reference: the death was not ordered after it";
		}
		if (fx->arena.free_count != 1) {
			return std::string("the slot was not freed");
		}
		return std::nullopt;
	};
	m.preemption_bound = bound;
	return kaos::check::check(m);
}

// ---- O-6: three destroyers -------------------------------------------------------------------

// On incarnation 1: the last release (T0 closes one handle), an explicit DESTROY close (T1)
// and a reaper (T2: pin, destroy, unpin). T3 waits for the slot, creates B, ends it with
// DESTROY, creates C, and then destroys incarnation 1 again, late. The generation moves once a
// death: C is alive at generation 3, after exactly two deaths.
template <class W> Result o6(const char* name, Bound bound = {})
{
	auto f = std::make_unique<Fx<W>>();
	Fx<W>* fx = f.get();
	ObjectHeader* o = &fx->slot(1);
	static u64 h1 = 0;
	Model m;
	m.name = name;
	fx->regions(m);
	m.counters = 3;
	m.reset = [fx, o] {
		fx->reset();
		h1 = 0;
		(void)fx->k.install(fx->t, *o, 1, kAll, true, h1); // a second handle: refs 2
	};
	m.threads = {
	    [fx] { (void)fx->k.cap_close(fx->t, h1, false); },
	    [fx] { (void)fx->k.cap_close(fx->t, fx->h0, true); },
	    [fx, o] {
		    if (fx->k.try_pin(*o, 1) == PinResult::pinned) {
			    fx->k.destroy(*o, 1);
			    fx->k.unpin(*o);
		    }
	    },
	    [fx, o] {
		    u64 h = 0;
		    for (u64 c : {kContents[1], kContents[2]}) {
			    std::int64_t freed = kaos::check::kernel_load(ko::kSlotFree);
			    while (fx->arena.free_count == 0) { // until the last death's part 2 has run
				    kaos::check::kernel_wait_above(ko::kSlotFree, freed);
				    freed = kaos::check::kernel_load(ko::kSlotFree);
			    }
			    if (fx->create(c, kAll, fx->kb[0], h) != Status::ok) {
				    kaos::check::expect(false, "T3's create failed");
				    return;
			    }
			    if (c == kContents[1]) {
				    (void)fx->k.cap_close(fx->t, h, true);
			    }
		    }
		    fx->k.destroy(*o, 1); // a destroyer for incarnation 1, long after its death
	    },
	};
	m.final = [o](std::span<const bool> done,
	              std::span<const std::int64_t>) -> std::optional<std::string> {
		static const char* who[] = {"T0 release", "T1 DESTROY", "T2 reaper",
		                            "T3 reuser (slot never freed)"};
		const u64 state = kaos::check::peek(&o->state);
		for (std::size_t i = 0; i < g_obs.killed.size(); ++i) {
			for (std::size_t j = i + 1; j < g_obs.killed.size(); ++j) {
				if (g_obs.killed[i] == g_obs.killed[j]) {
					return "koid " + std::to_string(g_obs.killed[i]) +
					       ": one incarnation ended twice";
				}
			}
		}
		if (ko::generation(state) != u64(g_obs.kills) + 1) {
			return "the generation moved to " + std::to_string(ko::generation(state)) + " after " +
			       std::to_string(g_obs.kills) + " deaths: a death moved it more than once";
		}
		if (auto e = all_done(done, who)) {
			return e;
		}
		if (g_obs.kills != 2) {
			return std::to_string(g_obs.kills) + " deaths, not 2: a destroyer ended an incarnation "
			                                     "twice, or ended the next one";
		}
		if ((state & (ko::kDead | ko::kPinMask)) != 0 || ko::generation(state) != 3) {
			return "state " + std::to_string(state) + ": C is not alive at generation 3";
		}
		if (kaos::check::peek(&body(*o).data) != kContents[2]) {
			return std::string("C's contents were lost");
		}
		return std::nullopt;
	};
	m.preemption_bound = bound;
	return kaos::check::check(m);
}

// ---- O-7: the table seqlock ------------------------------------------------------------------

// T0 closes the only handle to X and creates Y, whose handle takes the same table slot (the
// free list holds only that slot). T1 looks up the old handle, then the new one by its value
// (slot 1, generation 2) before or after it exists: the old one is Revoked or pins X while it
// lives; the new one is bad_handle (not yet installed) or pins Y. Never the other object.
template <class W> Result o7(const char* name, Mutation mu = {}, Bound bound = {})
{
	auto f = std::make_unique<Fx<W>>();
	Fx<W>* fx = f.get();
	Model m;
	m.name = name;
	fx->regions(m);
	m.counters = 3;
	m.reset = [fx] {
		fx->reset();
		fx->trim_free_list();
	};
	auto look = [fx](u64 h, u64 want_contents, const char* what) {
		typename ko::Kernel<W, Kinds<W>>::Pinned p;
		const Status s = fx->k.lookup(fx->t, h, kKind, 0, p);
		if (s != Status::ok) {
			return s;
		}
		if (W::load(&body(*p.obj).data, Order::relaxed) != want_contents) {
			kaos::check::expect(false,
			                    std::string(what) + " pinned the other object: the slot read torn");
		}
		return s;
	};
	m.threads = {
	    [fx] {
		    (void)fx->k.cap_close(fx->t, fx->h0, false);
		    u64 h = 0;
		    if (fx->create(kContents[1], kAll, fx->kb[0], h) != Status::ok) {
			    kaos::check::expect(false, "the reinstall failed");
		    }
		    if (h != ko::make_handle(2, 1)) {
			    kaos::check::expect(false, "the new handle did not take the closed slot");
		    }
	    },
	    [fx, look] {
		    const Status old = look(fx->h0, kContents[0], "the old handle");
		    if (old != Status::ok && old != Status::revoked) {
			    kaos::check::expect(false, "the old handle's lookup was neither ok nor revoked");
		    }
		    const Status now = look(ko::make_handle(2, 1), kContents[1], "the new handle");
		    if (now != Status::ok && now != Status::bad_handle) {
			    kaos::check::expect(false,
				                    "the new handle's lookup was " + std::to_string(u32(now)) +
				                        ", neither ok nor bad_handle: it read the slot torn");
		    }
	    },
	};
	m.final = [](std::span<const bool> done,
	             std::span<const std::int64_t>) -> std::optional<std::string> {
		static const char* who[] = {"T0 closer", "T1 reader"};
		return all_done(done, who);
	};
	m.mutation = mu;
	m.preemption_bound = bound;
	return kaos::check::check(m);
}

// ---- O-8: a stale close ----------------------------------------------------------------------

// X has two handles. T1 ends X with DESTROY and creates Y in its arena slot; T0 closes its own
// handle to X, perhaps after Y exists. Y's reference count is never touched.
template <class W> Result o8(const char* name, Bound bound = {})
{
	auto f = std::make_unique<Fx<W>>();
	Fx<W>* fx = f.get();
	ObjectHeader* o = &fx->slot(1);
	static u64 h1 = 0;
	Model m;
	m.name = name;
	fx->regions(m);
	m.counters = 3;
	m.reset = [fx, o] {
		fx->reset();
		h1 = 0;
		(void)fx->k.install(fx->t, *o, 1, kAll, true, h1);
	};
	m.threads = {
	    [fx] { (void)fx->k.cap_close(fx->t, h1, false); },
	    [fx, o] {
		    std::int64_t freed = kaos::check::kernel_load(ko::kSlotFree);
		    (void)fx->k.cap_close(fx->t, fx->h0, true);
		    while (fx->arena.free_count == 0) {
			    kaos::check::kernel_wait_above(ko::kSlotFree, freed);
			    freed = kaos::check::kernel_load(ko::kSlotFree);
		    }
		    u64 h = 0;
		    if (fx->create(kContents[1], kAll, fx->kb[0], h) != Status::ok) {
			    kaos::check::expect(false, "the create of Y failed");
		    }
		    (void)o;
	    },
	};
	m.final = [o](std::span<const bool> done,
	              std::span<const std::int64_t>) -> std::optional<std::string> {
		static const char* who[] = {"T0 stale closer", "T1 destroyer (slot never freed)"};
		if (auto e = all_done(done, who)) {
			return e;
		}
		const u64 state = kaos::check::peek(&o->state);
		const u64 refs_word = kaos::check::peek(&o->refs);
		const auto refs = static_cast<u32>(refs_word);
		if ((state & ko::kDead) != 0 || ko::generation(state) != 2) {
			return "state " + std::to_string(state) + ": Y is not alive at generation 2";
		}
		if (refs != 1) {
			return "Y has " + std::to_string(refs) +
			       " references, not 1: a close of X's handle "
			       "touched the next incarnation's count";
		}
		return std::nullopt;
	};
	m.preemption_bound = bound;
	return kaos::check::check(m);
}

// ---- O-10: reclaim with a helper --------------------------------------------------------------

// T0 closes X with DESTROY and then helps until the death is over, one step at a time; T1 is the
// reclaim thread. Every unit is done once, the object is finished once and the slot freed once.
template <class W> Result o10(const char* name, Bound bound = {})
{
	auto f = std::make_unique<Fx<W>>();
	Fx<W>* fx = f.get();
	ObjectHeader* o = &fx->slot(1);
	constexpr u64 kUnits = 3;
	Model m;
	m.name = name;
	fx->regions(m);
	m.regions.push_back(Region{std::span<std::byte>(reinterpret_cast<std::byte*>(&fx->rq.head), 8),
	                           -1, false, "reclaim"});
	m.counters = 3;
	m.reset = [fx] {
		fx->reset();
		g_units = kUnits;
	};
	m.threads = {
	    [fx, o] {
		    if (fx->k.cap_close(fx->t, fx->h0, true) != Status::ok) {
			    kaos::check::expect(false, "the close failed");
		    }
		    for (;;) {
			    const std::int64_t seen = kaos::check::kernel_load(ko::kReclaimStep);
			    const ko::Help h = fx->k.reclaim_help(*o, 2);
			    if (h == ko::Help::done) {
				    break;
			    }
			    if (h == ko::Help::busy) {
				    kaos::check::kernel_wait_above(ko::kReclaimStep, seen);
			    }
		    }
		    if (g_obs.scrubs != 1 || W::load(&o->koid, Order::relaxed) != 0) {
			    kaos::check::expect(false, "the helper returned before the death was over");
		    }
	    },
	    [fx] {
		    for (;;) {
			    const std::int64_t seen = kaos::check::kernel_load(ko::kReclaimStep);
			    if (fx->k.reclaim_run_one(0)) {
				    continue;
			    }
			    if (g_obs.scrubs != 0) {
				    break;
			    }
			    kaos::check::kernel_wait_above(ko::kReclaimStep, seen);
		    }
	    },
	};
	m.final = [fx](std::span<const bool> done,
	               std::span<const std::int64_t>) -> std::optional<std::string> {
		static const char* who[] = {"T0 requester", "T1 reclaim thread"};
		if (auto e = all_done(done, who)) {
			return e;
		}
		if (g_obs.units != int(kUnits) || g_obs.scrubs != 1 || fx->arena.free_count != 1 ||
		    fx->rq.head != 0 || fx->rq.tail != 0) {
			return std::to_string(g_obs.units) + " units, " + std::to_string(g_obs.scrubs) +
			       " finishes, " + std::to_string(fx->arena.free_count) + " slots freed";
		}
		return std::nullopt;
	};
	m.preemption_bound = bound;
	return kaos::check::check(m);
}

// ---- obj.handle-table ------------------------------------------------------------------------

// The handle carries GRANT and INSPECT. T0 closes it and creates an object with every right,
// whose handle takes the same table slot. T1 copies the old handle (GRANT only); T2 looks it up.
// A stale handle never resolves to the new object (Ath-01 inv. 1) and no right appears that the
// old handle lacked (inv. 2).
template <class W> Result handle_table(const char* name, Bound bound = {})
{
	auto f = std::make_unique<Fx<W>>();
	Fx<W>* fx = f.get();
	constexpr u32 kOld = ko::kRightGrant | ko::kRightInspect;
	Model m;
	m.name = name;
	fx->regions(m);
	m.counters = 3;
	m.reset = [fx] {
		fx->reset(kOld);
		fx->trim_free_list();
	};
	m.threads = {
	    [fx] {
		    (void)fx->k.cap_close(fx->t, fx->h0, false);
		    u64 h = 0;
		    (void)fx->create(kContents[1], kAll, fx->kb[0], h);
	    },
	    [fx] {
		    u64 out = 0;
		    if (fx->k.cap_copy(fx->t, fx->h0, ko::kRightGrant, 0, out) == Status::ok) {
			    ko::Resolved r{};
			    if (ko::resolve<W>(fx->t, out, 0, 0, r) == Status::ok && r.koid != kFirstKoid) {
				    kaos::check::expect(false, "a copy of the stale handle names the new object");
			    }
		    }
	    },
	    [fx] {
		    typename ko::Kernel<W, Kinds<W>>::Pinned p;
		    if (fx->k.lookup(fx->t, fx->h0, 0, 0, p) == Status::ok) {
			    if (W::load(&p.obj->koid, Order::relaxed) != kFirstKoid) {
				    kaos::check::expect(false, "the stale handle resolved to the new object");
			    }
			    if (p.rights & ~kOld) {
				    kaos::check::expect(false, "the stale handle grew rights it never had");
			    }
		    }
	    },
	};
	m.final = [](std::span<const bool> done,
	             std::span<const std::int64_t>) -> std::optional<std::string> {
		static const char* who[] = {"T0", "T1", "T2"};
		return all_done(done, who);
	};
	m.preemption_bound = bound;
	return kaos::check::check(m);
}

// ---- the case table --------------------------------------------------------------------------

using SC = OW<SCWorld>;
using WK = OW<CheckedWorld>;
template <PinFlaws P> using SCP = OW<SCWorld, P>;
template <LifeFlaws L> using SCL = OW<SCWorld, PinFlaws{}, L>;
template <LifeFlaws L> using WKL = OW<CheckedWorld, PinFlaws{}, L>;
template <TableFlaws T> using SCT = OW<SCWorld, PinFlaws{}, LifeFlaws{}, T>;

constexpr PinFlaws kRetiresAtTwo{.generation_max = 2};
constexpr PinFlaws kWrapsAtTwo{.never_retire = true, .generation_max = 2};

Mutation relax_rel(std::uint8_t t)
{
	Mutation m;
	m.relax_releases = t;
	return m;
}
Mutation relax_acq(std::uint8_t t)
{
	Mutation m;
	m.relax_acquires = t;
	return m;
}
S2 two_deaths(const char* name, Bound bound = {})
{
	return {.name = name, .reuses = 2, .tickets = {1, 2, 3}, .waiter = false, .bound = bound};
}
S2 late_reader(const char* name, Mutation mu = {}, Bound bound = {})
{
	return {.name = name, .tickets = {2, 2}, .waiter = false, .mutation = mu, .bound = bound};
}

// Every flaw's search runs at this preemption bound: each is caught within it in well under a
// second, and a counterexample inside a bound is a real one. Unbounded, some take minutes.
constexpr Bound kFlawBound = 2;
// The pass cases' full runs (model-full) are unbounded where the search ends in seconds. The
// kernel paths of O-1, O-2, O-6, O-7 (SC), O-8 and the handle table do not, so those carry a
// bound whose search stays under 15 s (tests/model/object/RESULTS.md); deeper bounds took
// minutes and caught nothing bound 2 does not. Their .smoke runs use --bound 2 (O-6: 1).

using E = Case::Expect;

// The case table: if it cannot be built, the run cannot start either.
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const Case cases[] = {
    // O-1: S2's base.
    {"obj.o1", E::pass, [] { return s2<SC>({.name = "obj.o1", .bound = 3}); }, nullptr, true},
    {"obj.o1.flaw.check-then-count", E::flaw,
	 [] {
	     return s2<SCP<PinFlaws{.check_then_count = true}>>({.name = "ctc", .bound = kFlawBound});
     },
	 "pinned"},
    {"obj.o1.flaw.free-ignoring-pins", E::flaw,
	 [] {
	     return s2<SCP<PinFlaws{.free_ignoring_pins = true}>>({.name = "fip", .bound = kFlawBound});
     },
	 "pinned"},
    {"obj.o1.flaw.drain-in-part1", E::flaw,
	 [] { return s2<SCP<PinFlaws{.drain_in_part1 = true}>>({.name = "dip", .bound = kFlawBound}); },
	 "stranded"},
    {"obj.o1.flaw.skip-part2-on-last-unpin", E::flaw,
	 [] {
	     return s2<SCP<PinFlaws{.skip_part2_on_last_unpin = true}>>(
	         {.name = "skip", .bound = kFlawBound});
     },
	 "leaked"},
    {"obj.o1.flaw.scrub-in-part1", E::flaw,
	 [] {
	     return s2<SCP<PinFlaws{.scrub_in_part1 = true}>>(
	         {.name = "sip", .waiter = false, .bound = kFlawBound});
     },
	 "scrub"},
    {"obj.o1.flaw.resume-by-index", E::flaw,
	 [] {
	     return s2<SC>(
	         {.name = "rbi", .tickets = {1}, .resume_by_index = true, .bound = kFlawBound});
     },
	 "ticket names"},
    // O-2: two deaths.
    {"obj.o2", E::pass, [] { return s2<SC>(two_deaths("obj.o2", 3)); }, nullptr, true},
    {"obj.o2.flaw.plain-claim-flag", E::flaw,
	 [] { return s2<SCP<PinFlaws{.plain_claim_flag = true}>>(two_deaths("pcf", kFlawBound)); },
	 "pinned"},
    {"obj.o2.flaw.equality-claim", E::flaw,
	 [] { return s2<SCP<PinFlaws{.equality_claim = true}>>(two_deaths("eqc", kFlawBound)); },
	 "pinned"},
    // O-3: D8.
    {"obj.o3.retire", E::pass, [] { return d8_retire<SCP<kRetiresAtTwo>>(); }, nullptr, true},
    {"obj.o3.retire.flaw.never-retire", E::flaw,
	 [] { return d8_retire<SCP<kWrapsAtTwo>>(kFlawBound); }, "freed for reuse"},
    {"obj.o3.overflow", E::pass, [] { return d8_overflow<SC>(); }, nullptr, true},
    {"obj.o3.overflow.flaw.no-pin-guard", E::flaw,
	 [] { return d8_overflow<SCP<PinFlaws{.no_pin_guard = true}>>(kFlawBound); },
	 "granted above the limit"},
    {"obj.o3.overflow.flaw.short-headroom", E::flaw,
	 [] {
	     return d8_overflow<OW<SCWorld, PinFlaws{}, LifeFlaws{}, TableFlaws{}, 0xFFFE>>(kFlawBound);
     },
	 "set the dead mark on a live object"},
    // O-4: the orders the code names.
    {"obj.o4.weak", E::pass, [] { return s2<WK>({.name = "obj.o4.weak", .waiter = false}); },
	 nullptr, true},
    {"obj.o4.weak.reader-of-reused", E::pass,
	 [] { return s2<WK>(late_reader("obj.o4.weak.reader-of-reused")); }, nullptr, true},
    {"obj.o4.weak.flaw.relaxed-create", E::flaw,
	 [] { return s2<WK>(late_reader("relaxed create", relax_rel(1), kFlawBound)); }, "pinned"},
    {"obj.o4.weak.flaw.relaxed-pin-acquire", E::flaw,
	 [] { return s2<WK>(late_reader("relaxed pin", relax_acq(2), kFlawBound)); }, "pinned"},
    // KNOWN GAP (s2.gap's): the reader's unpin release orders a load before part 2's poison,
    // load-before-store, which a model without load buffering cannot break.
    {"obj.o4.gap.relaxed-unpin-release", E::gap,
	 [] { return s2<WK>({.name = "gap", .waiter = false, .mutation = relax_rel(2)}); }},
    // O-5: the last reference against add_ref.
    {"obj.o5", E::pass, [] { return o5<SC>("obj.o5"); }, nullptr, true},
    {"obj.o5.weak", E::pass, [] { return o5<WK>("obj.o5.weak"); }, nullptr, true},
    {"obj.o5.flaw.add-ref-revives", E::flaw,
	 [] { return o5<SCL<LifeFlaws{.add_ref_revives = true}>>("revive", kFlawBound); },
	 "B's reference"},
    {"obj.o5.weak.flaw.release-ref-relaxed", E::flaw,
	 [] { return o5<WKL<LifeFlaws{.release_ref_relaxed = true}>>("relaxed release", kFlawBound); },
	 "B's reference"},
    // O-6: three destroyers.
    {"obj.o6", E::pass, [] { return o6<SC>("obj.o6", 2); }, nullptr, true},
    {"obj.o6.flaw.no-kill-claim", E::flaw,
	 [] { return o6<SCL<LifeFlaws{.no_kill_claim = true}>>("nkc", kFlawBound); }, "ended twice"},
    {"obj.o6.flaw.equality-kill-claim", E::flaw,
	 [] { return o6<SCL<LifeFlaws{.equality_kill_claim = true}>>("ekc", kFlawBound); },
	 "deaths, not 2"},
    {"obj.o6.flaw.kill-claim-after-add", E::flaw,
	 [] { return o6<SCL<LifeFlaws{.kill_claim_after_add = true}>>("kca", kFlawBound); },
	 "more than once"},
    // O-7: the table seqlock.
    {"obj.o7", E::pass, [] { return o7<SC>("obj.o7", {}, 4); }, nullptr, true},
    {"obj.o7.weak", E::pass, [] { return o7<WK>("obj.o7.weak"); }, nullptr, true},
    {"obj.o7.flaw.lookup-no-reread", E::flaw,
	 [] { return o7<SCT<TableFlaws{.lookup_no_reread = true}>>("nrr", {}, kFlawBound); }, "torn"},
    {"obj.o7.flaw.install-w0-first", E::flaw,
	 [] { return o7<SCT<TableFlaws{.install_w0_first = true}>>("w0f", {}, kFlawBound); }, "torn"},
    {"obj.o7.weak.flaw.no-reader-acquire", E::flaw,
	 [] { return o7<WK>("no reader acquire", relax_acq(2), kFlawBound); }, "torn"},
    // O-8: a stale close.
    {"obj.o8", E::pass, [] { return o8<SC>("obj.o8", 4); }, nullptr, true},
    {"obj.o8.flaw.close-releases-unpinned", E::flaw,
	 [] { return o8<SCL<LifeFlaws{.close_releases_unpinned = true}>>("cru", kFlawBound); },
	 "next incarnation"},
    // O-10: reclaim with a helper.
    {"obj.o10", E::pass, [] { return o10<SC>("obj.o10", 3); }, nullptr, true},
    {"obj.o10.weak", E::pass, [] { return o10<WK>("obj.o10.weak"); }, nullptr, true},
    {"obj.o10.flaw.help-leaves-queued", E::flaw,
	 [] { return o10<SCL<LifeFlaws{.help_leaves_queued = true}>>("hlq", kFlawBound); },
	 "two at one teardown"},
    {"obj.o10.flaw.pushed-twice", E::flaw,
	 [] { return o10<SCL<LifeFlaws{.pushed_twice = true}>>("p2", kFlawBound); },
	 "two at one teardown"},
    // The handle table.
    {"obj.handle-table", E::pass, [] { return handle_table<SC>("obj.handle-table", 3); }, nullptr,
	 true},
    {"obj.handle-table.weak", E::pass, [] { return handle_table<WK>("obj.handle-table.weak", 3); },
	 nullptr, true},
    {"obj.handle-table.flaw.close-keeps-generation", E::flaw,
	 [] {
	     return handle_table<SCT<TableFlaws{.close_keeps_generation = true}>>("ckg", kFlawBound);
     },
	 "new object"},
};

} // namespace

int main(int argc, char** argv)
{
	try {
		return kaos::model::run_cases(argc, argv, cases);
	} catch (...) {
		std::fputs("objects: an exception ended the run\n", stderr);
		return 2;
	}
}
