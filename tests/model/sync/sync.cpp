// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-04.4 §8's models of libroot's sync objects, and those of children (LLD-10.3 §8, LLD-10.2 §8),
// on the real code. addr_wait is a queue under a
// lock, as the kernel's is, so a wake goes to one sleeper and no other. A waiter lies on its
// thread's stack, which the checker does not see: its word is a cell of the thread's here, and
// what else is in it is mirrored when the object's lock is let go of.
#include "../harness.hpp"
#include "kaos/check/checked_world.hpp"
#include "spawn/outside.hpp"
#include "spawn/table.hpp"
#include "sync/semaphore.hpp"
#include "sync/table.hpp"

#include <array>
#include <cstdint>
#include <cstdio>

namespace {

namespace ck = kaos::check;
using namespace kaos::root::sync;
using ck::CheckedWorld;
using ck::Model;
using ck::Result;
using kaos::model::Case;
using kaos::root::Child;
using kaos::root::ChildState;
using kaos::root::ChildTable;
using kaos::root::wait_child;
using kaos::root::Waited;
using Why = std::optional<std::string>;

constexpr uint32_t kThreads = 3;
constexpr uint64_t kSoon = 1000; // a deadline: the checker says when it is over

struct Cells { // the checker's
	uint64_t bucket;
	std::array<uint64_t, kThreads> word; // the threads' waiters'
	alignas(8) std::array<uint32_t, 2> a;
	alignas(8) std::array<uint32_t, 2> b;
};
Cells g_cells;

struct Sleepers { // under the bucket's lock
	std::array<uint64_t, kThreads> thread, word;
	uint64_t count;
};
Sleepers g_sleepers;
std::array<uint64_t, 8> g_mirror; // under the object's
void (*g_reflect)();

std::array<std::int64_t, kThreads> g_told; // a thread's own count of its wakes
std::array<uintptr_t, kThreads> g_stack;

uint32_t self()
{
	return uint32_t(ck::current_thread());
}
template <class T> void observe_all(const T& of)
{
	uint64_t h = 0;
	for (const uint64_t v : of) {
		h = h * 1'000'003 + v + 1;
	}
	ck::observe(h);
}

template <Flaws F> struct Sys : CheckedWorld {
	static constexpr Flaws kFlaws = F;

	// A word on a thread's stack is that thread's cell.
	template <class T> static T* cell(T* p)
	{
		const auto a = reinterpret_cast<uintptr_t>(p);
		for (uint32_t i = 0; i < kThreads; i++) {
			if (g_stack[i] != 0 && a <= g_stack[i] && a + 0x4000 > g_stack[i]) {
				return reinterpret_cast<T*>(&g_cells.word[i]);
			}
		}
		return p;
	}
	static uint32_t load32(const uint32_t* p, Order o) { return CheckedWorld::load32(cell(p), o); }
	static void store32(uint32_t* p, uint32_t v, Order o) { CheckedWorld::store32(cell(p), v, o); }

	static bool wait(const uint32_t* at, uint32_t expected, uint64_t deadline)
	{
		const uint32_t* const p = cell(at);
		const uint32_t me = self();
		CheckedWorld::fence(Order::seq_cst);
		CheckedWorld::lock(&g_cells.bucket);
		observe_all(g_sleepers.thread);
		if (CheckedWorld::load32(p, Order::relaxed) != expected) {
			CheckedWorld::unlock(&g_cells.bucket);
			return true;
		}
		g_sleepers.thread[g_sleepers.count] = me + 1;
		g_sleepers.word[g_sleepers.count++] = reinterpret_cast<uint64_t>(p);
		CheckedWorld::unlock(&g_cells.bucket);
		if (deadline == kNoLimit) {
			ck::kernel_wait_above(int(me), g_told[me]++);
			return true;
		}
		if (!ck::kernel_wait_above_or_timeout(int(me), g_told[me])) {
			g_told[me]++;
			return true;
		}
		CheckedWorld::lock(&g_cells.bucket);
		observe_all(g_sleepers.thread);
		for (uint64_t i = 0; i < g_sleepers.count; i++) {
			if (g_sleepers.thread[i] == me + 1) {
				take_out(i);
				CheckedWorld::unlock(&g_cells.bucket);
				return false;
			}
		}
		CheckedWorld::unlock(&g_cells.bucket);
		ck::kernel_wait_above(int(me), g_told[me]++);
		return true;
	}
	static void wake(const uint32_t* at, uint32_t count)
	{
		const uint32_t* const p = cell(at);
		CheckedWorld::fence(Order::seq_cst);
		CheckedWorld::lock(&g_cells.bucket);
		observe_all(g_sleepers.thread);
		observe_all(g_sleepers.word);
		std::array<uint64_t, kThreads> woken{};
		uint32_t n = 0;
		for (uint64_t i = 0; i < g_sleepers.count && n < count;) {
			if (g_sleepers.word[i] == reinterpret_cast<uint64_t>(p)) {
				woken[n++] = g_sleepers.thread[i];
				take_out(i);
			} else {
				i++;
			}
		}
		CheckedWorld::unlock(&g_cells.bucket);
		for (uint32_t i = 0; i < n; i++) {
			ck::kernel_add(int(woken[i] - 1));
		}
	}
	static void hold(uint32_t* lock)
	{
		CheckedWorld::lock(lock);
		observe_all(g_mirror);
	}
	static void let_go(uint32_t* lock)
	{
		if (g_reflect != nullptr) {
			g_reflect();
		}
		CheckedWorld::unlock(lock);
	}
	static void enter() {}
	static void leave() {}
	static void blocked(Blocked* b)
	{
		if (b != nullptr) {
			CheckedWorld::store(&g_cells.word[self()], kWaiting, Order::relaxed);
		}
	}

  private:
	static void take_out(uint64_t at)
	{
		for (uint64_t i = at; i + 1 < g_sleepers.count; i++) {
			g_sleepers.thread[i] = g_sleepers.thread[i + 1];
			g_sleepers.word[i] = g_sleepers.word[i + 1];
		}
		g_sleepers.count--;
		g_sleepers.thread[g_sleepers.count] = g_sleepers.word[g_sleepers.count] = 0;
	}
};

template <class T> std::span<const std::byte> bytes_of(const T& t)
{
	return std::as_bytes(std::span(&t, 1));
}
Model model(const char* name)
{
	Model m;
	m.name = name;
	m.regions = {{std::as_writable_bytes(std::span(&g_cells, 1)), -1, false, "cells"}};
	m.folded = {bytes_of(g_sleepers), bytes_of(g_mirror)};
	m.counters = int(kThreads);
	return m;
}
void reset()
{
	g_cells = {};
	g_sleepers = {};
	g_mirror = {};
	g_told = {};
	g_stack = {};
	g_reflect = nullptr;
}
void begin()
{
	const char here = 0;
	g_stack[self()] = reinterpret_cast<uintptr_t>(&here) + 64;
}
Why unfinished(std::span<const bool> done)
{
	for (std::size_t i = 0; i < done.size(); i++) {
		if (!done[i]) {
			return "thread " + std::to_string(i) + " sleeps for ever";
		}
	}
	return std::nullopt;
}

// ---- The benaphore -----------------------------------------------------------------------------

template <Flaws F> Result benaphore()
{
	using S = Sys<F>;
	using B = Benaphore<S>;
	Model m = model("sync.benaphore");
	m.reset = reset;
	const auto once = [](uint64_t deadline) {
		begin();
		uint32_t* const word = &g_cells.a[0];
		if (!B::lock(word, deadline)) {
			return;
		}
		ck::expect(S::exchange32(&g_cells.b[0], 1, Order::relaxed) == 0, "two owners");
		S::store32(&g_cells.b[0], 0, Order::relaxed);
		B::unlock(word);
	};
	m.threads = {[=] { once(kNoLimit); }, [=] { once(kSoon); }, [=] { once(kNoLimit); }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		return ck::peek(&g_cells.a) == 0 ? Why{} : Why{"the lock is not free"};
	};
	return ck::check(m);
}

// ---- The semaphore -----------------------------------------------------------------------------

template <class S> struct Counting {
	static inline Semaphore<S> sem;
	static inline std::array<Answer, kThreads> got;

	static void start(int32_t count)
	{
		reset();
		sem = {};
		sem.init(count);
		got = {};
		g_reflect = [] {
			g_mirror = {};
			std::size_t i = 0;
			for (const Waiter* w = sem.line().first; w != nullptr; w = w->next) {
				g_mirror[i++] = reinterpret_cast<uint64_t>(w);
				g_mirror[i++] = uint64_t(w->needs);
			}
		};
	}
	static Model scenario(const char* name)
	{
		Model m = model(name);
		m.regions.push_back(
		    {std::as_writable_bytes(std::span(&sem, 1)).first(16), -1, false, "semaphore"});
		m.folded.push_back(bytes_of(sem).subspan(16));
		return m;
	}
	static void take(int32_t n, uint64_t deadline)
	{
		begin();
		const Answer a = sem.acquire(n, deadline);
		if (a == Answer::ok) { // the units were released before, or there from the start
			const uint32_t there =
			    CheckedWorld::fetch_add32(&g_cells.b[1], uint32_t(-n), Order::relaxed);
			ck::expect(there >= uint32_t(n), "a unit was made");
		}
		got[self()] = a;
		ck::observe(uint64_t(a));
	}
	static void give(int32_t n)
	{
		CheckedWorld::fetch_add32(&g_cells.b[1], uint32_t(n), Order::relaxed);
		(void)sem.release(n);
	}
	static int32_t left() { return int32_t(uint32_t(ck::peek(&sem))); }
};

// One wants two and gives up, one wants one, and three come in two parts.
template <Flaws F> Result units()
{
	using C = Counting<Sys<F>>;
	Model m = C::scenario("sync.sem");
	m.early_timeouts = true;
	m.reset = [] { C::start(0); };
	m.threads = {[] { C::take(2, kSoon); }, [] { C::take(1, kNoLimit); },
	             [] {
		             begin();
		             C::give(1);
		             C::give(2);
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		const int32_t want = 3 - (C::got[0] == Answer::ok ? 2 : 0) - 1;
		return C::got[1] == Answer::ok && C::left() == want ? Why{} : Why{"a unit was lost"};
	};
	return ck::check(m);
}

// Its end while one waits and one comes.
template <Flaws F> Result deletion()
{
	using C = Counting<Sys<F>>;
	Model m = C::scenario("sync.sem-delete");
	m.reset = [] { C::start(0); };
	m.threads = {[] { C::take(1, kNoLimit); }, [] { C::take(2, kSoon); },
	             [] {
		             begin();
		             C::give(1);
		             C::sem.close();
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		return unfinished(done);
	};
	return ck::check(m);
}

// ---- sem_t -------------------------------------------------------------------------------------

template <Flaws F> Result shared()
{
	using C = SharedCount<Sys<F>>;
	Model m = model("sync.sem_t");
	m.reset = reset;
	const auto wait = [](uint64_t deadline) {
		begin();
		if (C::wait(&g_cells.a[0], &g_cells.b[0], deadline)) {
			CheckedWorld::fetch_add32(&g_cells.b[1], 1, Order::relaxed);
		}
	};
	m.threads = {[=] { wait(kNoLimit); }, [=] { wait(kSoon); },
	             [] {
		             begin();
		             C::post(&g_cells.a[0], &g_cells.b[0]);
		             C::post(&g_cells.a[0], &g_cells.b[0]);
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		const uint64_t taken = ck::peek(&g_cells.b) >> 32;
		return uint32_t(ck::peek(&g_cells.a)) + taken == 2 ? Why{} : Why{"a unit was lost or made"};
	};
	return ck::check(m);
}

// ---- The numbers -------------------------------------------------------------------------------

// One is in the object while another deletes it and a third comes by with the number.
template <Flaws F> Result table()
{
	using T = Table<Sys<F>, uint64_t, 2, 3>;
	static T t;
	static typename T::Chunk chunk;
	static std::array<uint64_t, 2> objects;
	static int32_t id;
	static uint64_t freed;
	Model m = model("sync.table");
	m.regions.push_back({std::as_writable_bytes(std::span(&t, 1)), -1, false, "table"});
	m.regions.push_back({std::as_writable_bytes(std::span(&chunk, 1)), -1, false, "places"});
	m.folded.push_back(bytes_of(freed));
	m.reset = [] {
		reset();
		new (&t) T;
		chunk = {};
		freed = 0;
		id = t.add(&objects[0], [] { return &chunk; });
	};
	const auto free_it = [](const uint64_t* gone) {
		if (gone != nullptr) {
			ck::expect(gone == &objects[0], "another object was freed");
			ck::expect(freed++ == 0, "an object was freed twice");
		}
	};
	const auto leave = [=] { free_it(t.leave(id)); };
	const auto visit = [=] {
		uint64_t* gone = nullptr;
		const uint64_t* const o = t.enter(id, gone);
		free_it(gone);
		if (o != nullptr) {
			ck::expect(o == &objects[0] && freed == 0, "a call is in a freed object");
			ck::step("in the object");
			ck::expect(freed == 0, "a call is in a freed object");
			leave();
		}
	};
	m.threads = {visit, visit, [=] {
		             uint64_t* gone = nullptr;
		             if (t.enter(id, gone) != nullptr) {
			             ck::expect(t.remove(id), "deleted before");
			             leave();
		             }
		             const int32_t next = t.add(&objects[1], [] { return &chunk; });
		             ck::expect(next != id && t.enter(next, gone) == &objects[1], "a new number");
		             ck::expect(t.leave(next) == nullptr, "a live object was freed");
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		return freed == 1 ? Why{} : Why{"a deleted object was not freed"};
	};
	return ck::check(m);
}

// ---- Children ----------------------------------------------------------------------------------

template <class S> struct Family {
	static inline ChildTable<S> table;
	static inline std::array<Child, 2> child;
	static inline std::array<uint64_t, kThreads> got; // the pid that each was told of

	// The count of what has happened: libroot's event_now, event_wait and event_raise.
	struct Events {
		static uint32_t now() { return S::load32(&g_cells.a[0], Order::acquire); }
		static bool over() { return false; }
		static void wait(uint32_t seen) { (void)S::wait(&g_cells.a[0], seen, kNoLimit); }
	};
	static void raise()
	{
		S::fetch_add32(&g_cells.a[0], 1, Order::acq_rel);
		S::wake(&g_cells.a[0], UINT32_MAX);
	}

	static Model scenario(const char* name, std::size_t children)
	{
		Model m = model(name);
		m.regions.push_back(
		    {std::as_writable_bytes(std::span(&table, 1)).first(8), -1, false, "children"});
		m.folded.push_back(bytes_of(got));
		m.reset = [children] {
			reset();
			new (&table) ChildTable<S>;
			child = {};
			got = {};
			for (std::size_t i = 0; i < children; i++) {
				child[i].pid = int64_t(i) + 1;
				table.add(child[i]);
			}
			g_reflect = [] {
				g_mirror = {};
				std::size_t i = 0;
				for (const Child* c = table.first(); c != nullptr; c = c->next) {
					g_mirror[i++] =
					    uint64_t(c->pid) << 8 | uint64_t(c->state) << 1 | uint64_t(c->changed);
				}
			};
			g_reflect();
		};
		return m;
	}
	// The signal thread has found that it ended.
	static void end(std::size_t i, bool told_first)
	{
		if (told_first) {
			raise();
		}
		{
			const typename ChildTable<S>::Held held(table.lock());
			child[i].state = ChildState::Ended;
			child[i].changed = true;
		}
		S::store32(&g_cells.b[0], 1, Order::release); // SIGCHLD waits
		if (!told_first) {
			raise();
		}
	}
	static void wait(int64_t pid)
	{
		begin();
		Child news, *ended = nullptr;
		Events events;
		const Waited w = wait_child(table, {.pid = pid}, false, events, news, ended);
		if (w == Waited::Child) {
			ck::expect(ended != nullptr && ended->pid == news.pid, "another child's record");
			for (const uint64_t other : got) {
				ck::expect(other != uint64_t(news.pid), "a child was reported twice");
			}
			got[self()] = uint64_t(news.pid);
		} else {
			ck::expect(w == Waited::NoChild, "the wait ended without a child");
		}
		ck::observe(uint64_t(w));
	}
};

// Two wait, for any and for the second, while both end.
template <Flaws F> Result waiting()
{
	using T = Family<Sys<F>>;
	Model m = T::scenario("spawn.wait", 2);
	m.threads = {[] { T::wait(-1); }, [] { T::wait(2); },
	             [] {
		             begin();
		             T::end(0, false);
		             T::end(1, false);
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		return T::got[0] != 0 && (T::got[1] == 2 || T::got[0] == 2) ? Why{}
		                                                            : Why{"a child was forgotten"};
	};
	return ck::check(m);
}

// One waits for the child, and one in sigsuspend() for its signal.
template <Flaws F, bool kToldFirst> Result child_or_signal()
{
	using T = Family<Sys<F>>;
	Model m = T::scenario("sig.child-vs-wait", 1);
	m.threads = {[] { T::wait(-1); },
	             [] {
		             begin();
		             for (;;) {
			             const uint32_t seen = T::Events::now();
			             if (Sys<F>::load32(&g_cells.b[0], Order::acquire) != 0) {
				             return;
			             }
			             T::Events::wait(seen);
		             }
	             },
	             [] {
		             begin();
		             T::end(0, kToldFirst);
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		return unfinished(done);
	};
	return ck::check(m);
}

// A signal to a child that ignores it, or blocks and then ignores it, until it has a handler: it
// must never be ended by it.
template <Flaws F> Result to_a_listener()
{
	using S = Sys<F>;
	static kaos::root::TeamPage page;
	static bool ends;
	constexpr uint64_t kBit = 1u << 15, kBlocked = kBit << kaos::root::kBlockedShift;
	Model m = model("sig.kill-vs-listen");
	m.regions.push_back({std::as_writable_bytes(std::span(&page, 1)), -1, false, "page"});
	m.folded.push_back(bytes_of(ends));
	m.reset = [] {
		reset();
		page = {};
		page.ignored = kBlocked;
		ends = false;
	};
	m.threads = {[] {
		             begin();
		             ends = kaos::root::is_mine_to_do<S>(
		                 page, kBit, [] { S::fetch_add32(&g_cells.a[0], 1, Order::acq_rel); });
		             ck::observe(uint64_t(ends));
	             },
	             [] {
		             begin();
		             S::fetch_add(&page.ignored, kBit, Order::seq_cst);
		             S::fetch_add(&page.ignored, uint64_t{0} - kBlocked, Order::seq_cst);
		             S::store32(&page.listening, 1, Order::release);
		             S::fence(Order::seq_cst);
		             S::fetch_add(&page.ignored, uint64_t{0} - kBit, Order::seq_cst);
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		return ends ? Why{"it was ended by a signal that it never let end it"} : Why{};
	};
	return ck::check(m);
}

using E = Case::Expect;
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const Case kCases[] = {
    {"sync.benaphore", E::pass, benaphore<Flaws{}>, nullptr, true},
    {"sync.benaphore.flaw.wake-forgotten", E::flaw, benaphore<Flaws{.wake_forgotten = true}>,
	 "sleeps for ever"},
    {"sync.sem", E::pass, units<Flaws{}>, nullptr, true},
    {"sync.sem.flaw.part-lost", E::flaw, units<Flaws{.part_lost = true}>, "lost"},
    {"sync.sem.flaw.jumps-queue", E::flaw, units<Flaws{.jumps_queue = true}>, "a unit was made"},
    {"sync.sem-delete", E::pass, deletion<Flaws{}>, nullptr, true},
    {"sync.sem_t", E::pass, shared<Flaws{}>, nullptr, true},
    {"sync.sem_t.flaw.no-fence", E::flaw, shared<Flaws{.no_fence = true}>, "sleeps for ever"},
    {"sync.table", E::pass, table<Flaws{}>, nullptr, true},
    {"sync.table.flaw.freed-twice", E::flaw, table<Flaws{.freed_twice = true}>, "freed twice"},
    {"spawn.wait", E::pass, waiting<Flaws{}>, nullptr, true},
    {"spawn.wait.flaw.looks-late", E::flaw, waiting<Flaws{.looks_late = true}>, "sleeps for ever"},
    {"sig.child-vs-wait", E::pass, child_or_signal<Flaws{}, false>, nullptr, true},
    {"sig.child-vs-wait.flaw.told-first", E::flaw, child_or_signal<Flaws{}, true>,
	 "sleeps for ever"},
    {"sig.kill-vs-listen", E::pass, to_a_listener<Flaws{}>, nullptr, true},
    {"sig.kill-vs-listen.flaw.asks-early", E::flaw, to_a_listener<Flaws{.asks_early = true}>,
	 "never let end it"},
};

} // namespace

int main(int argc, char** argv)
{
	try {
		return kaos::model::run_cases(argc, argv, kCases);
	} catch (...) {
		std::fputs("sync: an exception ended the run\n", stderr);
		return 2;
	}
}
