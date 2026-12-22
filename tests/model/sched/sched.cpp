// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-02.5 §8's models, on the kernel's own Scheduler and load words. A model thread is a core.
//
// sched.load-words: a core publishes twice; two readers accept no mixture of two publications.
// sched.early-wake: core 0 blocks a thread that core 1 wakes: it runs once, on one core, and never
// before core 0 has saved it.
// sched.timer-cancel: core 0's timer expires a context's node while core 1 drops the context's
// last reference and makes another, in the same slot if that is free: the node is taken once, and
// the expiry never touches the new one.
// sched.slice-budget: three cores take slices of one budget and give back what they do not use, as
// a refill comes: in no period is more used than the budget. sched.refill-vs-throttle: core 0 finds
// a thread's budget spent as core 1 refills it: the thread runs, now or by the refill, and is not
// left throttled with time to spend.
//
// The model's words are the locks, the object headers and kick_pending. What the locks cover is
// plain: it follows from their order. The hints that placement reads without a lock (nr_queued,
// cflags) are read as they are, never stale; a wrong one only places a thread badly.
#include "../harness.hpp"
#include "kaos/check/checked_world.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <sched/scheduler.hpp>

namespace {

namespace ck = kaos::check;
namespace obj = kaos::object;
namespace sched = kaos::core::sched;
using ck::CheckedWorld;
using ck::Model;
using ck::Region;
using ck::Result;
using kaos::model::Case;
using kaos::sync::Order;
using std::uint32_t;
using std::uint64_t;
using std::uint8_t;

constexpr uint32_t kCores = 2, kSlots = 4; // slot 0 is never issued
constexpr std::int64_t kQuit = 100;        // on a core's counter: the thread has run
constexpr uint64_t kMs = 1'000'000;

struct SlotMemory {
	alignas(4096) std::array<std::byte, kSlots * sizeof(sched::ThreadSlot)> bytes;
};
SlotMemory g_threads, g_contexts;
obj::ArenaDesc g_thread_arena, g_context_arena;
std::array<obj::ReclaimQueue, kCores> g_reclaim;
std::array<obj::KoidBlock, kCores> g_koids;
std::array<sched::SchedCore, kCores> g_cores;
std::array<sched::ThreadSlot*, kCores> g_current;
std::array<std::int64_t, kCores> g_seen;
std::array<kaos_core_load, kCores> g_loads;
uint32_t g_setup_core;
uint64_t g_now;
bool g_saved;
uint32_t g_runs;

// Every 32-bit lock's word in the model, by the lock's address; entered in `reset`.
struct Locks {
	std::array<uint64_t, 16> word;
	std::array<const uint32_t*, 16> of;
	uint32_t count;

	void add(const uint32_t* p) { of[count++] = p; }
	uint64_t* find(const uint32_t* p)
	{
		for (uint32_t i = 0; i < count; i++) {
			if (of[i] == p) {
				return &word[i];
			}
		}
		ck::expect(false, "a lock the model does not know");
		return word.data();
	}
};
Locks g_locks;

uint32_t self()
{
	const int t = ck::current_thread();
	return t >= 0 ? uint32_t(t) : g_setup_core;
}

template <sched::SchedFlaws F> struct World : CheckedWorld {
	static constexpr sched::SchedFlaws sched_flaws = F;
	static constexpr obj::TableFlaws table_flaws{.no_reuse_delay =
	                                                 true}; // a slot is reused at once
	static uint32_t core() { return self(); }
	// The object library's doorbells, after the cores' kicks.
	static void signal(unsigned n) { ck::kernel_add(int(kCores + n)); }
	// A word outside the model's regions is read as it is, so the reader's history must have it.
	static void observe(uint64_t v) { ck::observe(v); }
	static uint32_t load32(const uint32_t* p, Order o)
	{
		const uint32_t v = CheckedWorld::load32(p, o);
		observe(v);
		return v;
	}
	static void lock32(uint32_t* p) { CheckedWorld::lock(g_locks.find(p)); }
	static void unlock32(uint32_t* p) { CheckedWorld::unlock(g_locks.find(p)); }
	static uint64_t table_frame_alloc() { return 0; }
	static void* table_frame(uint64_t) { return nullptr; }
	static void table_frame_free(uint64_t) {}
};

template <class M> struct Platform {
	using W = M;
	using Kernel = obj::Kernel<W, kaos::core::object::Kinds<W>>;

	static Kernel& objects()
	{
		static Kernel k;
		return k;
	}
	// What no scenario reaches.
	static uint64_t context_alloc() { return 0; }
	static void context_free(uint64_t) {}
	static kaos::crucible::ThreadContext* context_at(uint64_t) { return nullptr; }
	static uint64_t context_pfn(uint64_t) { return 0; }
	static uint64_t vlenb() { return 0; }
	static uint64_t vec_alloc() { return 0; }
	static void vec_free(uint64_t) {}
	static uint64_t vec_frames() { return 0; }
	static bool space_create(kaos::crucible::sv::Space&, uint32_t) { return false; }
	static void space_destroy(kaos::crucible::sv::Space&) {}
	static void charge_frames(uint32_t, std::int64_t) {}
	static bool unmap_all(kaos::core::object::DomainSlot&) { return true; }
	static void step_abandon(sched::ThreadSlot&) {}
	static void domain_empty(kaos::core::object::DomainSlot&) {}
	static void write_exit_word(sched::ThreadSlot&) {}
	static void poll(uint32_t) {}

	static sched::SchedCore& sched_core(uint32_t core) { return g_cores[core]; }
	static uint64_t started() { return (uint64_t{1} << kCores) - 1; }
	static uint64_t now_ns() { return g_now; }
	static void timer_arm(uint64_t) {}
	static void kick(uint32_t core) { ck::kernel_add(int(core)); }
	static sched::ThreadSlot* current(uint32_t core) { return g_current[core]; }
	static void set_current(uint32_t core, sched::ThreadSlot* t) { g_current[core] = t; }
	static kaos_core_load& load(uint32_t core) { return g_loads[core]; }
	static void save(uint32_t, sched::ThreadSlot&)
	{
		ck::step("save");
		g_saved = true;
	}
	static void resume(uint32_t core, sched::ThreadSlot&)
	{
		if (ck::current_thread() < 0) { // `reset` puts it on core 0
			return;
		}
		// Woken before it left core 0, it goes on there with nothing saved.
		ck::expect(core == 0 || g_saved, "a thread ran before its core had saved it");
		g_runs++;
		for (uint32_t i = 0; i < kCores; i++) {
			ck::kernel_add(int(i), kQuit);
		}
	}
	static bool idle(uint32_t core)
	{
		ck::kernel_wait_above(int(core), g_seen[core]);
		g_seen[core] = ck::kernel_load(int(core));
		if (g_seen[core] >= kQuit) {
			return false;
		}
		sched::Scheduler<Platform>::on_kick(core);
		return true;
	}
};

template <class P> using Sched = sched::Scheduler<P>;

template <class T> Region words(T& at, std::size_t bytes, const char* name)
{
	return Region{std::as_writable_bytes(std::span(&at, 1)).subspan(0, bytes), -1, false, name};
}

template <class T> T& slot_at(SlotMemory& m, uint32_t i)
{
	return *reinterpret_cast<T*>(m.bytes.data() + std::size_t{i} * sizeof(T));
}

void common(Model& m)
{
	m.regions = {words(g_locks.word, sizeof(g_locks.word), "locks"),
	             words(g_thread_arena.lock, 8, "arena"), words(g_context_arena.lock, 8, "arena")};
	for (sched::SchedCore& c : g_cores) {
		m.regions.push_back(words(c.kick_pending, 8, "kick_pending"));
	}
	for (uint32_t i = 1; i < 3; i++) {
		m.regions.push_back(words(slot_at<sched::SchedContextSlot>(g_contexts, i).header,
		                          sizeof(obj::ObjectHeader), "context"));
	}
	m.regions.push_back(words(slot_at<sched::ThreadSlot>(g_threads, 1).header,
	                          sizeof(obj::ObjectHeader), "thread"));
	m.counters = int(kCores + obj::kReclaimStep + 1);
}

template <class P> void reset_state()
{
	g_locks = {};
	g_setup_core = 0;
	g_now = 0;
	g_saved = false;
	g_runs = 0;
	g_current = {};
	g_seen = {};
	g_loads = {};
	g_koids = {};
	const auto arena = [](obj::ArenaDesc& a, SlotMemory& m, obj::Kind kind, std::size_t bytes) {
		std::memset(m.bytes.data(), 0, m.bytes.size());
		a = {};
		a.kind = uint8_t(kind);
		a.slot_bytes = uint32_t(bytes);
		a.capacity = kSlots;
		a.base = reinterpret_cast<uint64_t>(m.bytes.data());
		P::objects().arenas[a.kind] = &a;
	};
	arena(g_thread_arena, g_threads, obj::Kind::thread, sizeof(sched::ThreadSlot));
	arena(g_context_arena, g_contexts, obj::Kind::sched_context, sizeof(sched::SchedContextSlot));
	for (obj::ReclaimQueue& q : g_reclaim) {
		q = {};
	}
	P::objects().reclaim = g_reclaim.data();
	P::objects().cores = kCores;
	P::objects().koids = {};
	Sched<P>::init();
	for (uint32_t c = 0; c < kCores; c++) {
		Sched<P>::core_init(c);
		g_locks.add(&g_cores[c].core_lock);
		g_locks.add(&g_cores[c].deadline_lock);
	}
	for (uint32_t i = 1; i < 3; i++) {
		g_locks.add(&slot_at<sched::SchedContextSlot>(g_contexts, i).ctx_lock);
	}
	g_locks.add(&slot_at<sched::ThreadSlot>(g_threads, 1).lock);
}

// A context without a budget, with one reference.
template <class P> sched::SchedContextSlot& make_context(uint64_t& gen)
{
	kaos_sched_config cfg{};
	cfg.kind = KAOS_SCHED_TIMESHARE;
	cfg.priority = 37;
	obj::ObjectHeader* o = &slot_at<sched::SchedContextSlot>(g_contexts, 0).header;
	const obj::Status s = P::objects().make(
	    uint8_t(obj::Kind::sched_context), 0,
	    [&](obj::ObjectHeader& h) {
		    sched::context_init(sched::context_of(h), cfg, 10 * kMs, g_now, uint16_t(self()));
	    },
	    0, g_koids[self()], 1, o, gen);
	ck::expect(s == obj::Status::ok, "no context");
	return sched::context_of(*o);
}
// 10 ms in 100: its refill timer goes to this core's tree.
template <class P> void set_budget(sched::SchedContextSlot& x)
{
	kaos_sched_config cfg{};
	cfg.kind = KAOS_SCHED_TIMESHARE;
	cfg.priority = 37;
	cfg.budget_ns = 10 * kMs;
	cfg.period_ns = 100 * kMs;
	ck::expect(Sched<P>::configure(x, cfg, false) == KAOS_OK, "no budget");
}

std::optional<std::string> unfinished(std::span<const bool> done)
{
	for (const bool d : done) {
		if (!d) {
			return "a thread never finished";
		}
	}
	return std::nullopt;
}

template <class W> Result early_wake()
{
	using P = Platform<W>;
	Model m;
	m.name = "sched.early-wake";
	common(m);
	m.reset = [] {
		reset_state<P>();
		uint64_t gen = 0;
		(void)make_context<P>(gen);
		obj::ObjectHeader* o = nullptr;
		(void)P::objects().make(
		    uint8_t(obj::Kind::thread), 0,
		    [](obj::ObjectHeader& h) {
			    sched::ThreadSlot& t = sched::thread_of(h);
			    t.sched = 1;
			    t.state = sched::State::Created;
		    },
		    0, g_koids[0], 1, o, gen);
		(void)Sched<P>::start(slot_at<sched::ThreadSlot>(g_threads, 1));
		Sched<P>::schedule(0);
	};
	m.threads = {[] {
		             Sched<P>::block(0, slot_at<sched::ThreadSlot>(g_threads, 1));
		             Sched<P>::schedule(0);
	             },
	             [] {
		             Sched<P>::wake(slot_at<sched::ThreadSlot>(g_threads, 1));
		             Sched<P>::schedule(1);
	             }};
	m.final = [](std::span<const bool> done,
	             std::span<const std::int64_t>) -> std::optional<std::string> {
		if (auto why = unfinished(done)) {
			return why;
		}
		const sched::ThreadSlot& t = slot_at<sched::ThreadSlot>(g_threads, 1);
		if (g_runs != 1 || (g_current[0] == &t) == (g_current[1] == &t)) {
			return "the thread did not run exactly once, on one core";
		}
		return std::nullopt;
	};
	return ck::check(m);
}

template <class W> Result timer_cancel()
{
	using P = Platform<W>;
	static uint64_t gen;
	Model m;
	m.name = "sched.timer-cancel";
	common(m);
	m.reset = [] {
		reset_state<P>();
		set_budget<P>(make_context<P>(gen));
		g_now = 200 * kMs;
	};
	m.threads = {[] { Sched<P>::on_timer(0); },
	             [] {
		             P::objects().release_ref(
		                 slot_at<sched::SchedContextSlot>(g_contexts, 1).header, gen);
		             uint64_t next = 0;
		             set_budget<P>(make_context<P>(next));
	             }};
	m.final = [](std::span<const bool> done,
	             std::span<const std::int64_t>) -> std::optional<std::string> {
		if (auto why = unfinished(done)) {
			return why;
		}
		if (g_cores[0].timer_count != 0 || g_cores[0].timer_root != 0) {
			return "a dead context's timer is still set";
		}
		if (g_cores[1].timer_count != 1 || g_cores[1].timer_min != 300 * kMs) {
			return "the new context's timer is wrong";
		}
		if (g_context_arena.hwm - 1 - g_context_arena.free_count != 1) {
			return "a context was lost";
		}
		return std::nullopt;
	};
	return ck::check(m);
}

// The budget word, and what was used of each period.
constexpr uint64_t kBudget = 4;
uint64_t g_budget;
std::array<uint64_t, 2> g_used;

template <class W, bool Blind> void spend(uint64_t want, uint64_t use)
{
	const uint64_t w = sched::budget_take<W>(&g_budget, want);
	const uint64_t slice = w & sched::kBudgetLeft, used = slice < use ? slice : use;
	g_used[w >> 48] += used;
	sched::budget_give_back<W, Blind>(&g_budget, w >> 48, slice - used);
}
template <class W, bool Blind> Result slice_budget()
{
	Model m;
	m.name = "sched.slice-budget";
	m.regions = {words(g_budget, sizeof(g_budget), "budget")};
	m.reset = [] {
		g_budget = kBudget;
		g_used = {};
	};
	m.threads = {[] { spend<W, Blind>(kBudget, 1); },
	             [] {
		             spend<W, Blind>(3, 3);
		             spend<W, Blind>(kBudget, kBudget);
	             },
	             [] { spend<W, Blind>(kBudget, 2); },
	             [] { sched::budget_refill<W>(&g_budget, kBudget); }};
	m.final = [](std::span<const bool> done,
	             std::span<const std::int64_t>) -> std::optional<std::string> {
		if (auto why = unfinished(done)) {
			return why;
		}
		const uint64_t w = ck::peek(&g_budget);
		if (w >> 48 != 1 || g_used[0] > kBudget ||
		    g_used[1] + (w & sched::kBudgetLeft) != kBudget) {
			return "a period had more than its budget";
		}
		return std::nullopt;
	};
	return ck::check(m);
}

template <class W> Result refill_vs_throttle()
{
	using P = Platform<W>;
	Model m;
	m.name = "sched.refill-vs-throttle";
	common(m);
	m.regions.push_back(words(slot_at<sched::SchedContextSlot>(g_contexts, 1).budget, 8, "budget"));
	m.reset = [] {
		reset_state<P>();
		uint64_t gen = 0;
		sched::SchedContextSlot& x = make_context<P>(gen);
		g_setup_core = 1; // the refill is core 1's
		set_budget<P>(x);
		g_setup_core = 0;
		x.budget = sched::budget_word(0, 0);
		obj::ObjectHeader* o = nullptr;
		(void)P::objects().make(
		    uint8_t(obj::Kind::thread), 0,
		    [](obj::ObjectHeader& h) {
			    sched::ThreadSlot& t = sched::thread_of(h);
			    t.sched = 1;
			    t.state = sched::State::Created;
		    },
		    0, g_koids[0], 1, o, gen);
		(void)Sched<P>::start(slot_at<sched::ThreadSlot>(g_threads, 1));
		g_saved = true; // it has not run since
		g_now = 100 * kMs;
	};
	m.threads = {[] { Sched<P>::schedule(0); },
	             [] {
		             Sched<P>::on_timer(1);
		             Sched<P>::schedule(1);
	             }};
	m.final = [](std::span<const bool> done,
	             std::span<const std::int64_t>) -> std::optional<std::string> {
		if (slot_at<sched::ThreadSlot>(g_threads, 1).state == sched::State::Throttled) {
			return "a thread is throttled, and has a budget";
		}
		if (auto why = unfinished(done)) {
			return why;
		}
		return g_runs == 1 ? std::nullopt : std::optional<std::string>("it did not run once");
	};
	return ck::check(m);
}

// The published words, and a reader of LLD-02.1 §4.9 that gives up instead of trying again.
alignas(64) kaos_core_load g_load;

template <class W> void read_load()
{
	const uint64_t s1 = W::load(&g_load.seq, Order::acquire);
	if ((s1 & 1) != 0) {
		return;
	}
	const uint64_t busy = W::load(&g_load.busy_ns, Order::relaxed);
	const uint64_t since = W::load(&g_load.since_ns, Order::relaxed);
	const uint64_t running = W::load(&g_load.running, Order::relaxed);
	W::fence(Order::acquire);
	if (W::load(&g_load.seq, Order::relaxed) != s1) {
		return;
	}
	// Runs from 10, idles from 30.
	const bool whole = s1 == 0   ? busy == 0 && since == 0 && running == 0
	                   : s1 == 2 ? busy == 0 && since == 10 && running == 1
	                             : busy == 20 && since == 30 && running == 0;
	ck::expect(whole, "a torn reading was accepted");
}

template <class W> Result load_words()
{
	Model m;
	m.name = "sched.load-words";
	m.regions = {Region{std::as_writable_bytes(std::span(&g_load, 1)), 0, false, "load"}};
	m.reset = [] { g_load = {}; };
	m.threads = {[] {
		             kaos::core::publish_load<W>(g_load, 10, true);
		             kaos::core::publish_load<W>(g_load, 30, false);
	             },
	             read_load<W>, read_load<W>};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) {
		return unfinished(done);
	};
	return ck::check(m);
}

struct PlainSequence : CheckedWorld { // Athanor as built: no order at all
	static uint64_t load(const void* p, Order) { return CheckedWorld::load(p, Order::relaxed); }
	static void store(void* p, uint64_t v, Order) { CheckedWorld::store(p, v, Order::relaxed); }
	static void fence(Order) {}
};

using E = Case::Expect;
// The case table: if it cannot be built, the run cannot start either.
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const Case kCases[] = {
    {"sched.load-words", E::pass, load_words<CheckedWorld>, nullptr, true},
    {"sched.load-words.flaw.plain-sequence", E::flaw, load_words<PlainSequence>, "torn"},
    {"sched.timer-cancel", E::pass, timer_cancel<World<{}>>, nullptr, true},
    {"sched.timer-cancel.flaw.unchecked", E::flaw,
	 timer_cancel<World<sched::SchedFlaws{.cancel_unchecked = true}>>, "timer_armed(ref) != 0"},
    {"sched.timer-cancel.flaw.expire-dead", E::flaw,
	 timer_cancel<World<sched::SchedFlaws{.expire_dead = true}>>, "timer_armed(ref) == 0"},
    {"sched.early-wake", E::pass, early_wake<World<{}>>, nullptr, true},
    {"sched.early-wake.flaw.ignore-on-core", E::flaw,
	 early_wake<World<sched::SchedFlaws{.ignore_on_core = true}>>, "before its core had saved it"},
    {"sched.slice-budget", E::pass, slice_budget<CheckedWorld, false>, nullptr, true},
    {"sched.slice-budget.flaw.give-back-blind", E::flaw, slice_budget<CheckedWorld, true>,
	 "more than its budget"},
    {"sched.refill-vs-throttle", E::pass, refill_vs_throttle<World<{}>>, nullptr, true},
    {"sched.refill-vs-throttle.flaw.throttle-blind", E::flaw,
	 refill_vs_throttle<World<sched::SchedFlaws{.throttle_blind = true}>>, "is throttled"},
};

} // namespace

int main(int argc, char** argv)
{
	try {
		return kaos::model::run_cases(argc, argv, kCases);
	} catch (...) {
		std::fputs("sched: an exception ended the run\n", stderr);
		return 2;
	}
}
