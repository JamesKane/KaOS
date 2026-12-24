// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-04.3 §8's models: `looper.sleep` on the step with which a looper falls asleep, and
// `wait.walk` on the table of who waits for whom.
#include "../harness.hpp"
#include "app/looper/sleeping.hpp"
#include "app/looper/wait_table.hpp"
#include "kaos/check/checked_world.hpp"

#include <array>
#include <cstdint>
#include <cstdio>

namespace {

namespace ck = kaos::check;
using namespace BPrivate;
using ck::CheckedWorld;
using ck::Model;
using ck::Result;
using kaos::model::Case;
using kaos::sync::Order;
using Why = std::optional<std::string>;

uint32_t self()
{
	return uint32_t(ck::current_thread());
}
template <class T> std::span<const std::byte> bytes_of(const T& t)
{
	return std::as_bytes(std::span(&t, 1));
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

// ---- Falling asleep ----------------------------------------------------------------------------

// One message is posted within the team, and one comes through a source: a word that a peer
// writes, and a bell. The bell's half is a stand-in for the transport's ring, with the second look
// that a Source::arm() owes.
struct Loop {
	uint64_t lock;
	uint64_t queued;
	alignas(8) uint32_t asleep;
	alignas(8) uint32_t armed;
	uint64_t written;
	uint64_t bits; // the signal's
};
Loop g_loop;

struct Guard {
	explicit Guard(uint64_t& lock) : lock_(&lock) { CheckedWorld::lock(lock_); }
	~Guard() { CheckedWorld::unlock(lock_); }
	Guard(const Guard&) = delete;
	Guard& operator=(const Guard&) = delete;

  private:
	uint64_t* lock_;
};

constexpr uint64_t kLocal = 1;
constexpr uint64_t kBell = 2;

void raise(uint64_t bits)
{
	CheckedWorld::fetch_or(&g_loop.bits, bits, Order::acq_rel);
	ck::kernel_add(0);
}

template <SleepFlaws F, bool kSecondLook> void looper()
{
	uint64_t taken = 0;
	uint64_t read = 0;
	bool active = true;
	for (std::int64_t rung = 0; taken + read < 2;) {
		if (active) {
			const auto look = [&] {
				const uint64_t there = CheckedWorld::load(&g_loop.written, Order::acquire);
				return std::exchange(read, there) != there;
			};
			if (look()) {
				continue;
			}
			CheckedWorld::store32(&g_loop.armed, 1, Order::seq_cst);
			CheckedWorld::fence(Order::seq_cst);
			if (kSecondLook && look()) {
				continue;
			}
			active = false;
		}
		{
			const Guard hold(g_loop.lock);
			taken += CheckedWorld::exchange(&g_loop.queued, 0, Order::relaxed);
		}
		if (taken + read == 2 ||
		    !fall_asleep<CheckedWorld, Guard, F>(g_loop.lock, g_loop.asleep, [] {
			    return CheckedWorld::load(&g_loop.queued, Order::relaxed) != 0;
		    })) {
			continue;
		}
		ck::kernel_wait_above(0, rung++);
		{
			const Guard hold(g_loop.lock);
			CheckedWorld::store32(&g_loop.asleep, 0, Order::relaxed);
		}
		active = (CheckedWorld::exchange(&g_loop.bits, 0, Order::acq_rel) & kBell) != 0;
	}
}

template <SleepFlaws F, bool kSecondLook> Result sleeping()
{
	Model m;
	m.name = "looper.sleep";
	m.regions = {{std::as_writable_bytes(std::span(&g_loop, 1)), -1, false, "looper"}};
	m.counters = 1;
	m.reset = [] { g_loop = {}; };
	m.threads = {looper<F, kSecondLook>,
	             [] {
		             bool wake = false;
		             {
			             const Guard hold(g_loop.lock);
			             CheckedWorld::store(&g_loop.queued, 1, Order::relaxed);
			             wake = wakes<CheckedWorld>(g_loop.asleep);
		             }
		             if (wake) {
			             raise(kLocal);
		             }
	             },
	             [] {
		             CheckedWorld::store(&g_loop.written, 1, Order::release);
		             CheckedWorld::fence(Order::seq_cst);
		             if (CheckedWorld::exchange32(&g_loop.armed, 0, Order::acq_rel) != 0) {
			             raise(kBell);
		             }
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		return unfinished(done);
	};
	return ck::check(m);
}

// ---- Who waits for whom ------------------------------------------------------------------------

constexpr uint32_t kThreads = 3;
constexpr uint32_t kFirst = with_state(8, kWaiting); // each asks once

struct Cells {
	std::array<uint64_t, kThreads> lock{}; // each looper's
	std::array<WaitLooper, kThreads> looper;
	alignas(8) std::array<uint32_t, 4> slot{}; // of the thread's request
};
Cells g_cells;
// The counters: a wake of each thread's request, the arrival of each one's question, the worker's.
constexpr int kAsked = int(kThreads);
constexpr int kWorker = int(2 * kThreads);
std::array<WaitRecord, kThreads> g_record; // under the table's lock
struct Seen {
	uint64_t cycles, refused, limited;
};
Seen g_seen;
void (*g_look)();

struct World : CheckedWorld {
	// What is below the lock is not the checker's: a thread has seen it once it has the lock.
	static void lock(uint64_t* at)
	{
		CheckedWorld::lock(at);
		g_look();
	}
	static void wake(const uint32_t* slot) { ck::kernel_add(int(slot - g_cells.slot.data())); }
};
template <WaitFlaws F> struct Waits {
	using Table = WaitTable<World, F>;
	static inline Table table;

	static Model scenario(const char* name)
	{
		Model m;
		m.name = name;
		m.regions = {{std::as_writable_bytes(std::span(&g_cells, 1)), -1, false, "cells"},
		             {std::as_writable_bytes(std::span(&table, 1)).first(8), -1, false, "table"}};
		m.folded = {bytes_of(g_record), bytes_of(table).subspan(8), bytes_of(g_seen)};
		m.counters = int(2 * kThreads + 1);
		m.reset = [] {
			new (&table) Table;
			g_cells = {};
			for (uint32_t i = 0; i < kThreads; i++) {
				g_cells.looper[i].thread = i + 1;
			}
			g_record = {};
			g_seen = {};
			g_look = [] {
				uint64_t h = 0;
				for (const std::span<const std::byte> part :
				     {bytes_of(g_record), bytes_of(table).subspan(8)}) {
					for (const std::byte b : part) {
						h = h * 1'000'003 + uint64_t(b) + 1;
					}
				}
				ck::observe(h);
			};
		};
		return m;
	}

	// None of them can move: each one's reason to wait is there now.
	static void told(const WaitCycle& cycle)
	{
		g_seen.cycles++;
		uint32_t refused = 0;
		for (const WaitRecord* r = cycle.first; r != nullptr; r = r->via) {
			const WaitRecord* const next = r->via == nullptr ? cycle.first : r->via;
			if (r->kind == WaitKind::lock) {
				ck::expect(CheckedWorld::load(&r->on->owner, Order::acquire) == next->thread,
				           "a thread that can move is in a cycle");
				continue;
			}
			const uint32_t word = CheckedWorld::load32(r->slot, Order::acquire);
			refused += slot_state(word) == kDeadlock ? 1 : 0;
			ck::expect(word == r->word || slot_state(word) == kDeadlock,
			           "a thread that can move is in a cycle");
		}
		ck::expect(refused == (cycle.forever && cycle.reply ? 1 : 0), "not one of them is told");
		g_seen.refused += refused;
	}
	static void begin(WaitKind kind, uint32_t on, bool forever)
	{
		WaitRecord& r = g_record[self()];
		r = {.kind = kind,
		     .forever = forever,
		     .word = kFirst,
		     .on = &g_cells.looper[on],
		     .slot = &g_cells.slot[self()],
		     .thread = self() + 1,
		     .looper = nullptr,
		     .next = nullptr,
		     .via = nullptr};
		table.begin(r, told);
	}

	static void lock(uint32_t looper)
	{
		begin(WaitKind::lock, looper, true);
		CheckedWorld::lock(&g_cells.lock[looper]);
		table.end(g_record[self()]);
		CheckedWorld::store(&g_cells.looper[looper].owner, self() + 1, Order::release);
	}
	static void unlock(uint32_t looper)
	{
		CheckedWorld::store(&g_cells.looper[looper].owner, 0, Order::release);
		CheckedWorld::unlock(&g_cells.lock[looper]);
	}
	static void ask(uint32_t looper, bool forever = true)
	{
		const uint32_t me = self();
		uint32_t* const slot = &g_cells.slot[me];
		CheckedWorld::store32(slot, kFirst, Order::release);
		ck::kernel_add(kAsked + int(me));
		begin(WaitKind::reply, looper, forever);
		for (std::int64_t n = 0;;) {
			const SlotState s = slot_state(CheckedWorld::load32(slot, Order::acquire));
			if (s != kWaiting && s != kDetached) {
				break;
			}
			if (forever) {
				ck::kernel_wait_above(int(me), n++);
			} else if (ck::kernel_wait_above_or_timeout(int(me), n)) {
				g_seen.limited = 1;
				break;
			}
		}
		table.end(g_record[me]);
	}
	static void question(uint32_t asker) { ck::kernel_wait_above(kAsked + int(asker), 0); }
	// The message's end.
	static void answer(uint32_t asker)
	{
		uint32_t* const slot = &g_cells.slot[asker];
		for (;;) {
			const uint32_t word = CheckedWorld::load32(slot, Order::acquire);
			if (slot_state(word) != kWaiting && slot_state(word) != kDetached) {
				return; // told that it is of no use
			}
			if (CheckedWorld::cas32(slot, word, with_state(word, kAnswered), Order::acq_rel)) {
				World::wake(slot);
				return;
			}
		}
	}
};

// Two loopers ask each other. One is refused, whichever comes second.
template <WaitFlaws F> Result mutual()
{
	using W = Waits<F>;
	Model m = W::scenario("wait.walk");
	const auto handler = [](uint32_t other) {
		W::ask(other);
		W::question(other);
		W::answer(other);
	};
	m.threads = {[=] { handler(1); }, [=] { handler(0); }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		return g_seen.refused == 1 ? Why{} : Why{"not one of them was refused"};
	};
	return ck::check(m);
}

// Three in a ring: 0 has its lock and asks 1; 1 asks 2; 2 wants the lock of 0.
template <WaitFlaws F> Result ring()
{
	using W = Waits<F>;
	Model m = W::scenario("wait.walk-ring");
	m.threads = {[] {
		             W::lock(0);
		             W::ask(1);
		             W::unlock(0);
	             },
	             [] {
		             W::ask(2);
		             W::question(0);
		             W::answer(0);
	             },
	             [] {
		             W::question(1);
		             W::lock(0);
		             W::unlock(0);
		             W::answer(1);
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		return unfinished(done);
	};
	return ck::check(m);
}

// 0 has its lock and asks 1, which hands the request to the worker 2 and then wants that lock.
template <WaitFlaws F> Result handed()
{
	using W = Waits<F>;
	Model m = W::scenario("wait.walk-handed");
	m.threads = {[] {
		             W::lock(0);
		             W::ask(1);
		             W::unlock(0);
	             },
	             [] {
		             W::question(0);
		             CheckedWorld::cas32(&g_cells.slot[0], kFirst, with_state(kFirst, kDetached),
					                     Order::acq_rel);
		             ck::kernel_add(kWorker);
		             W::lock(0);
		             W::unlock(0);
	             },
	             [] {
		             ck::kernel_wait_above(kWorker, 0);
		             W::answer(0);
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		return g_seen.cycles == 0 ? Why{} : Why{"a cycle where there is none"};
	};
	return ck::check(m);
}

// The same two with a time limit on the request: nobody is refused, and the limit ends it.
template <WaitFlaws F> Result limited()
{
	using W = Waits<F>;
	Model m = W::scenario("wait.walk-limited");
	m.threads = {[] {
		             W::lock(0);
		             W::ask(1, false);
		             W::unlock(0);
	             },
	             [] {
		             W::question(0);
		             W::lock(0);
		             W::unlock(0);
		             W::answer(0);
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		return g_seen.refused == 0 ? Why{} : Why{"a wait with a limit was refused"};
	};
	return ck::check(m);
}

using E = Case::Expect;
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const Case kCases[] = {
    {"looper.sleep", E::pass, sleeping<SleepFlaws{}, true>, nullptr, true},
    {"looper.sleep.flaw.late", E::flaw, sleeping<SleepFlaws{.late = true}, true>,
	 "sleeps for ever"},
    {"looper.sleep.flaw.one-look", E::flaw, sleeping<SleepFlaws{}, false>, "sleeps for ever"},
    {"wait.walk", E::pass, mutual<WaitFlaws{}>, nullptr, true},
    {"wait.walk-ring", E::pass, ring<WaitFlaws{}>, nullptr, true},
    {"wait.walk-handed", E::pass, handed<WaitFlaws{}>, nullptr, true},
    {"wait.walk-limited", E::pass, limited<WaitFlaws{}>, nullptr, true},
    {"wait.walk-handed.flaw.blind", E::flaw, handed<WaitFlaws{.blind = true}>, "can move"},
    {"wait.walk-handed.flaw.no-detached", E::flaw, handed<WaitFlaws{.no_detached = true}>,
	 "can move"},
};

} // namespace

int main(int argc, char** argv)
{
	try {
		return kaos::model::run_cases(argc, argv, kCases);
	} catch (...) {
		std::fputs("loopers: an exception ended the run\n", stderr);
		return 2;
	}
}
