// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-04.2 §8's models: `conn.close` on the way a silent connection is taken back, and `conn.wait`
// on the line of those who wait at a connection's sending side.
#include "../harness.hpp"
#include "app/transport/closing.hpp"
#include "app/transport/line.hpp"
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

template <class T> std::span<const std::byte> bytes_of(const T& t)
{
	return std::as_bytes(std::span(&t, 1));
}
std::byte* at(uint64_t& word)
{
	return reinterpret_cast<std::byte*>(&word);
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

// ---- Taking a connection back -------------------------------------------------------------------

constexpr uint64_t kMessages = 2;
struct Closing {
	uint64_t tail;
	uint64_t head;
	uint64_t state;
};
Closing g_closing;
struct Arrived { // how often each message did; each half has one writer
	std::array<uint64_t, kMessages> by_ring;
	std::array<uint64_t, kMessages> by_other;
};
Arrived g_arrived;

template <ClosingFlaws F> void taker()
{
	Closing& c = g_closing;
	for (uint64_t head = 0;;) {
		if (CheckedWorld::load(&c.tail, Order::acquire) != head) {
			g_arrived.by_ring[head++]++;
			CheckedWorld::store(&c.head, head, Order::release);
			continue;
		}
		const bool closed = take_back<CheckedWorld, F>(at(c.state), at(c.tail), head);
		ck::kernel_add(0);
		if (closed) {
			return;
		}
	}
}
template <ClosingFlaws F> void sender()
{
	Closing& c = g_closing;
	std::int64_t seen = 0;
	bool ended = false;
	for (uint64_t n = 0; n < kMessages; n++) {
		ended = ended || CheckedWorld::load(&c.state, Order::acquire) >= uint64_t{kClosed};
		if (ended) { // another way
			g_arrived.by_other[n]++;
			continue;
		}
		CheckedWorld::store(&c.tail, n + 1, Order::release);
		CheckedWorld::fence(Order::seq_cst); // the end of the ring's publish()
		for (;;) {
			const Fate fate = fate_of<CheckedWorld, F>(at(c.state), at(c.head), n + 1);
			if (fate == Fate::undecided) {
				ck::kernel_wait_above(0, seen++); // where the kit sleeps for a moment
				continue;
			}
			if (fate == Fate::again) {
				ended = true;
				g_arrived.by_other[n]++;
			}
			ck::expect(fate != Fate::gone, "the receiver has not gone");
			break;
		}
	}
}
template <ClosingFlaws F> Result closing()
{
	Model m;
	m.name = "conn.close";
	m.regions = {{std::as_writable_bytes(std::span(&g_closing, 1)), -1, false, "connection"}};
	m.counters = 1;
	m.folded = {bytes_of(g_arrived)};
	m.reset = [] {
		g_closing = {};
		g_arrived = {};
	};
	m.threads = {taker<F>, sender<F>};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		for (uint64_t n = 0; n < kMessages; n++) {
			const uint64_t times = g_arrived.by_ring[n] + g_arrived.by_other[n];
			if (times != 1) {
				return "a message arrived " + std::to_string(times) + " times";
			}
		}
		return std::nullopt;
	};
	return ck::check(m);
}

// ---- Waiting at the sending side ----------------------------------------------------------------

constexpr uint32_t kThreads = 3;
constexpr int kBell = 0;       // the counters: the connection's signal,
constexpr int kAsked = 1;      // a question that is in the ring,
constexpr int kWoken = 2;      // and each waiter's word
constexpr uint32_t kSlots = 1; // of the send ring

struct Shared {
	uint64_t lock;
	uint64_t heard;                   // of the bell
	std::array<uint64_t, 2> question; // ids
	uint64_t asked;
	std::array<uint64_t, 2> reply; // ids
	uint64_t replies;
	uint64_t read; // by this side, under the lock
	uint64_t answer_armed;
	uint64_t used;     // slots, by this side
	uint64_t released; // by the other
	uint64_t space_seen;
	uint64_t space_armed;
	uint64_t gone;
};
Shared g_shared;
std::array<Waiter, kThreads> g_waiter; // under the lock, and so the line

template <LineFlaws F, bool kSeenLate = false> struct Side {
	static inline Line<Side, F> line;
	// kSeenLate: the threshold is above what there is when it is set.

	static uint64_t own(uint64_t& word) { return CheckedWorld::load(&word, Order::relaxed); }

	void lock()
	{
		CheckedWorld::lock(&g_shared.lock);
		uint64_t h = 0;
		for (const std::span<const std::byte> part : {bytes_of(g_waiter), bytes_of(line)}) {
			for (const std::byte b : part) {
				h = h * 1'000'003 + uint64_t(b) + 1;
			}
		}
		ck::observe(h);
	}
	void unlock() { CheckedWorld::unlock(&g_shared.lock); }
	bool dead() { return CheckedWorld::load(&g_shared.gone, Order::acquire) != 0; }
	void answers()
	{
		const uint64_t there = CheckedWorld::load(&g_shared.replies, Order::acquire);
		for (uint64_t n = own(g_shared.read); n < there; n++) {
			if (Waiter* const w = line.asker(uint32_t(own(g_shared.reply[n]))); w != nullptr) {
				line.serve(*this, *w);
			}
			CheckedWorld::store(&g_shared.read, n + 1, Order::relaxed);
		}
	}
	bool fits(const Waiter&)
	{
		const uint64_t released = CheckedWorld::load(&g_shared.released, Order::acquire);
		CheckedWorld::store(&g_shared.space_seen, released, Order::relaxed);
		return own(g_shared.used) - released < kSlots;
	}
	bool prepare(bool space)
	{
		CheckedWorld::store(&g_shared.answer_armed, 1, Order::relaxed);
		CheckedWorld::fence(Order::seq_cst);
		const bool nothing =
		    CheckedWorld::load(&g_shared.replies, Order::acquire) == own(g_shared.read);
		return (!space || prepare_space()) && nothing;
	}
	bool prepare_space()
	{
		const uint64_t before = kSeenLate ? CheckedWorld::load(&g_shared.released, Order::acquire)
		                                  : own(g_shared.space_seen);
		if (before == own(g_shared.used)) {
			return true;
		}
		CheckedWorld::store(&g_shared.space_armed, 1, Order::relaxed);
		CheckedWorld::fence(Order::seq_cst);
		return CheckedWorld::load(&g_shared.released, Order::acquire) == before;
	}
	void unprepare()
	{
		CheckedWorld::store(&g_shared.answer_armed, 0, Order::relaxed);
		CheckedWorld::store(&g_shared.space_armed, 0, Order::relaxed);
	}
	// A deadline of 1 may pass at any time.
	bool sleep(uint64 deadline)
	{
		const auto heard = std::int64_t(own(g_shared.heard));
		if (deadline == 0) {
			ck::kernel_wait_above(kBell, heard);
		} else if (ck::kernel_wait_above_or_timeout(kBell, heard)) {
			return false;
		}
		CheckedWorld::store(&g_shared.heard, uint64_t(ck::kernel_load(kBell)), Order::relaxed);
		return true;
	}
	static int counter_of(const uint32& word)
	{
		for (uint32_t i = 0; i < kThreads; i++) {
			if (&word == &g_waiter[i].word) {
				return kWoken + int(i);
			}
		}
		ck::expect(false, "a word of nobody");
		return kWoken;
	}
	bool wait(const uint32& word, uint32 seen, uint64 deadline)
	{
		if (deadline == 0) {
			ck::kernel_wait_above(counter_of(word), seen);
			return true;
		}
		return !ck::kernel_wait_above_or_timeout(counter_of(word), seen);
	}
	void wake(const uint32& word) { ck::kernel_add(counter_of(word)); }

	// Outgoing::send's order of steps.
	static void ask(uint32_t id, bool early, uint64 deadline)
	{
		Side c;
		Waiter& w = g_waiter[ck::current_thread()];
		c.lock();
		w.id = id;
		const uint64_t n = own(g_shared.asked);
		CheckedWorld::store(&g_shared.question[n], id, Order::relaxed);
		CheckedWorld::store(&g_shared.asked, n + 1, Order::release);
		ck::kernel_add(kAsked);
		if (early) {
			line.look(c); // before this one is in the line
		}
		const WaitEnd end = line.wait(c, w, deadline);
		c.unlock();
		ck::expect(end == WaitEnd::done || deadline != 0 || c.dead(), "an answer was missed");
	}
	static void put()
	{
		Side c;
		Waiter& w = g_waiter[ck::current_thread()];
		c.lock();
		w.for_space = true;
		if (!c.dead() && (line.wanted() || !c.fits(w)) && line.wait(c, w, 0) != WaitEnd::done) {
			ck::expect(c.dead(), "no end, and no space");
			c.unlock();
			return;
		}
		if (!c.dead()) {
			ck::expect(c.fits(w), "there is no room for who was let in");
			CheckedWorld::store(&g_shared.used, own(g_shared.used) + 1, Order::relaxed);
			line.look(c);
		}
		c.unlock();
	}
	// The other side.
	static void answer(uint64_t n)
	{
		ck::kernel_wait_above(kAsked, std::int64_t(n));
		(void)CheckedWorld::load(&g_shared.asked, Order::acquire);
		CheckedWorld::store(&g_shared.reply[n],
		                    CheckedWorld::load(&g_shared.question[n], Order::relaxed),
		                    Order::relaxed);
		CheckedWorld::store(&g_shared.replies, n + 1, Order::release);
		CheckedWorld::fence(Order::seq_cst);
		if (CheckedWorld::load(&g_shared.answer_armed, Order::relaxed) != 0) {
			ck::kernel_add(kBell);
		}
	}
	static void release()
	{
		CheckedWorld::store(&g_shared.released,
		                    CheckedWorld::load(&g_shared.released, Order::relaxed) + 1,
		                    Order::release);
		CheckedWorld::fence(Order::seq_cst);
		if (CheckedWorld::load(&g_shared.space_armed, Order::relaxed) != 0) {
			ck::kernel_add(kBell);
		}
	}
	static void die()
	{
		CheckedWorld::store(&g_shared.gone, 1, Order::release);
		ck::kernel_add(kBell); // the dispatcher raises the signal
	}

	static Result run(const char* name, std::vector<std::function<void()>> threads)
	{
		Model m;
		m.name = name;
		m.regions = {{std::as_writable_bytes(std::span(&g_shared, 1)), -1, false, "connection"}};
		m.folded = {bytes_of(g_waiter), bytes_of(line)};
		m.counters = kWoken + int(kThreads);
		m.reset = [] {
			g_shared = {};
			g_shared.used = kSlots; // full
			g_waiter = {};
			new (&line) Line<Side, F>;
		};
		m.threads.assign(threads.begin(), threads.end());
		m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
			return unfinished(done);
		};
		return ck::check(m);
	}
};

template <LineFlaws F, bool kEarly = false> Result answers()
{
	using S = Side<F>;
	return S::run("conn.wait", {[] { S::ask(1, kEarly, 0); }, [] { S::ask(2, kEarly, 0); },
	                            [] {
		                            S::answer(0);
		                            S::answer(1);
	                            }});
}
template <LineFlaws F> Result space()
{
	using S = Side<F>;
	return S::run("conn.wait-space", {[] { S::ask(1, false, 0); }, [] { S::put(); },
	                                  [] {
		                                  S::release();
		                                  S::answer(0);
	                                  }});
}
// The answer comes only when the space has been used: whoever reads for both must hear of both.
template <LineFlaws F, bool kSeenLate = false> Result space_first()
{
	using S = Side<F, kSeenLate>;
	return S::run("conn.wait-space-first", {[] { S::ask(1, false, 0); },
	                                        [] {
		                                        S::put();
		                                        ck::kernel_add(kAsked);
	                                        },
	                                        [] {
		                                        S::release();
		                                        ck::kernel_wait_above(kAsked, 1);
		                                        S::answer(0);
	                                        }});
}
template <LineFlaws F> Result late()
{
	using S = Side<F>;
	return S::run("conn.wait-late", {[] { S::ask(1, false, 1); }, [] { S::ask(2, false, 0); },
	                                 [] {
		                                 S::answer(0);
		                                 S::answer(1);
	                                 }});
}
template <LineFlaws F> Result death()
{
	using S = Side<F>;
	return S::run("conn.wait-death",
	              {[] { S::ask(1, false, 0); }, [] { S::put(); }, [] { S::die(); }});
}

using E = Case::Expect;
constexpr LineFlaws kGood{};
constexpr LineFlaws kNotHandedOn{.not_handed_on = true};
constexpr LineFlaws kSpaceUntold{.space_untold = true};
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const Case kCases[] = {
    {"conn.close", E::pass, closing<ClosingFlaws{}>, nullptr, true},
    {"conn.close.flaw.no-fence", E::flaw, closing<ClosingFlaws{.no_fence = true}>, "arrived"},
    {"conn.close.flaw.no-look", E::flaw, closing<ClosingFlaws{.no_look = true}>, "arrived"},
    {"conn.wait", E::pass, answers<kGood>, nullptr, true},
    {"conn.wait-space", E::pass, space<kGood>, nullptr, true},
    {"conn.wait-space-first", E::pass, space_first<kGood>, nullptr, true},
    {"conn.wait-late", E::pass, late<kGood>, nullptr, true},
    {"conn.wait-death", E::pass, death<kGood>, nullptr, true},
    {"conn.wait.flaw.not-handed-on", E::flaw, answers<kNotHandedOn>, "sleeps for ever"},
    {"conn.wait.flaw.looked-early", E::flaw, answers<kGood, true>, "sleeps for ever"},
    {"conn.wait-space-first.flaw.seen-late", E::flaw, space_first<kGood, true>, "sleeps for ever"},
    {"conn.wait-space-first.flaw.space-untold", E::flaw, space_first<kSpaceUntold>,
	 "sleeps for ever"},
};

} // namespace

int main(int argc, char** argv)
{
	try {
		return kaos::model::run_cases(argc, argv, kCases);
	} catch (...) {
		std::fputs("transport: an exception ended the run\n", stderr);
		return 2;
	}
}
