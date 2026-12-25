// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-10.4 §8's models of a pipe, on lib/pipe's own code with a queue of a few entries and chunks
// of one word. A write is a word that says whose it is, twice if it takes two chunks: a torn or a
// stale one shows.
#include "../harness.hpp"
#include "fd/round.hpp"
#include "kaos/check/checked_world.hpp"
#include "kaos/pipe/end.hpp"
#include "kaos/sync/native_world.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

namespace ck = kaos::check;
using namespace kaos::pipe;
using ck::Model;
using ck::Result;
using kaos::model::Case;
using kaos::sync::NativeWorld;
using Why = std::optional<std::string>;

constexpr int kThreads = 4;
enum Counter : int { kData, kSpace, kGone, kDeath, kNever, kCounters };

template <u64 Entries, u64 Chunks> struct Small {
	static constexpr u64 kEntries = Entries, kChunks = Chunks, kChunkBytes = 8, kWhole = 16;
	static constexpr std::size_t kLine = 16, kPage = 64;
};

// Thread 0 can be killed between any two of its steps, if a thread adds to kDeath.
bool g_mortal;
void live()
{
	if (g_mortal && ck::current_thread() == 0 && ck::kernel_load(kDeath) != 0) {
		ck::kernel_wait_above(kNever, 0);
	}
}
template <Flaws F> struct World : ck::CheckedWorld {
	using Base = ck::CheckedWorld;
	static constexpr Flaws pipe_flaws = F;

	static u64 load(const void* p, Order o) { return live(), Base::load(p, o); }
	static void store(void* p, u64 v, Order o) { live(), Base::store(p, v, o); }
	static u64 exchange(void* p, u64 v, Order o) { return live(), Base::exchange(p, v, o); }
	static u64 fetch_or(void* p, u64 v, Order o) { return live(), Base::fetch_or(p, v, o); }
	static u64 fetch_and(void* p, u64 v, Order o) { return live(), Base::fetch_and(p, v, o); }
	static bool cas(void* p, u64 e, u64 v, Order o) { return live(), Base::cas(p, e, v, o); }
	static void copy(void* to, const void* from, std::size_t n) { live(), Base::copy(to, from, n); }
};

alignas(64) std::array<std::byte, 2560> g_memory;
std::array<std::int64_t, kThreads> g_told;
struct Got { // what the readers have
	std::array<u64, 8> word;
	u64 count;
};
Got g_got;

template <class S> std::span<std::byte> memory()
{
	static_assert(Layout<S>::kSize <= sizeof g_memory);
	return std::span(g_memory).first(Layout<S>::kSize);
}

// What the kernel does for an end.
template <Flaws F> struct End {
	bool limit = false;

	static bool gone() { return ck::kernel_load(kGone) != 0; }
	static bool peer_gone_now() { return gone(); }
	static void ring(Side side)
	{
		live();
		ck::kernel_add(side == Side::Readers ? kData : kSpace);
	}
	template <class Look> Slept sleep(Side side, const Look& look)
	{
		if (!look()) {
			return Slept::Woken;
		}
		const int bell = side == Side::Readers ? kData : kSpace;
		std::int64_t& told = g_told[std::size_t(ck::current_thread())];
		if (limit && !F.sleeps_for_ever) {
			if (ck::kernel_wait_above_or_timeout(bell, told)) {
				return Slept::TimeOver;
			}
		} else {
			ck::kernel_wait_above(bell, told);
		}
		told = ck::kernel_load(bell);
		return Slept::Woken;
	}
};

template <Flaws F, class S> Queue<World<F>, S> queue()
{
	auto q = Queue<World<F>, S>::attach(memory<S>());
	ck::expect(q.has_value(), "it is no pipe");
	if (!q) {
		std::abort(); // expect() has ended the run
	}
	return *q;
}

// Two words, or one short write, that say whose they are.
std::array<u64, 2> words_of(u64 who)
{
	return {who << 32 | 0x55, who << 32 | 0xAA};
}
void got(std::span<const std::byte> bytes)
{
	std::array<u64, 2> w{};
	if (bytes.size() == 16) {
		std::memcpy(w.data(), bytes.data(), 16);
		ck::expect(w == words_of(w[0] >> 32), "a write was torn");
		g_got.word[g_got.count++] = w[0] >> 32;
	} else {
		ck::expect(bytes.size() == 1, "a write was cut");
		g_got.word[g_got.count++] = std::to_integer<u64>(bytes[0]);
	}
	ck::observe(g_got.word[g_got.count - 1]);
}
std::span<const std::byte> bytes_of(const std::array<u64, 2>& w)
{
	return std::as_bytes(std::span(w));
}

template <class S> Model model(const char* name)
{
	Model m;
	m.name = name;
	m.regions = {{memory<S>().subspan(S::kLine), -1, false, "pipe"}};
	m.folded = {std::as_bytes(std::span(&g_got, 1)), std::as_bytes(std::span(g_told))};
	m.counters = kCounters;
	m.max_depth = 4000;
	m.reset = [] {
		g_memory = {};
		(void)Queue<NativeWorld, S>::format(memory<S>());
		g_told = {};
		g_got = {};
		g_mortal = false;
	};
	return m;
}

// What is still in the pipe at the end, by the newest value of each word.
template <class S> Got rest()
{
	alignas(64) std::array<std::byte, sizeof g_memory> copy = g_memory;
	for (std::size_t i = S::kLine; i < Layout<S>::kSize; i += 8) {
		const u64 v = ck::peek(&g_memory[i]);
		std::memcpy(&copy[i], &v, 8);
	}
	Got g = g_got;
	auto q = Queue<NativeWorld, S>::attach(copy);
	std::array<std::byte, 16> to{};
	for (Moved m;
	     q && (m = q->read(to, true)).outcome == Outcome::Done && g.count < g.word.size();) {
		u64 w = 0;
		std::memcpy(&w, to.data(), m.bytes < 8 ? m.bytes : 8);
		g.word[g.count++] = m.bytes == 1 ? w : w >> 32;
	}
	return g;
}
Why all_of(Got g, std::span<const u64> want)
{
	const auto end = g.word.begin() + std::ptrdiff_t(g.count);
	std::sort(g.word.begin(), end);
	return std::equal(g.word.begin(), end, want.begin(), want.end())
	           ? Why{}
			   : Why{"a write was lost or doubled"};
}
Why unfinished(std::span<const bool> done, std::size_t first = 0)
{
	for (std::size_t i = first; i < done.size(); i++) {
		if (!done[i]) {
			return "thread " + std::to_string(i) + " sleeps for ever";
		}
	}
	return std::nullopt;
}

// ---- pipe.order: nobody sleeps -----------------------------------------------------------------

template <Flaws F, class S> void put(u64 who, bool large)
{
	auto q = queue<F, S>();
	const std::array<u64, 2> w = words_of(who);
	const std::byte small{static_cast<unsigned char>(who)};
	const Moved m = q.write(large ? bytes_of(w) : std::span(&small, 1), true);
	ck::expect(m.outcome == Outcome::Done || m.outcome == Outcome::Blocked,
	           "a sound pipe is broken");
	if (m.outcome == Outcome::Done) {
		return;
	}
	g_got.word[g_got.count++] = who; // it said that it is not there
	ck::observe(who);
}
template <Flaws F, class S> void get()
{
	auto q = queue<F, S>();
	std::array<std::byte, 16> to{};
	const Moved m = q.read(to, true);
	ck::expect(m.outcome == Outcome::Done || m.outcome == Outcome::Blocked,
	           "a sound pipe is broken");
	ck::observe(m.bytes);
	if (m.outcome == Outcome::Done) {
		got(std::span(to).first(m.bytes));
	}
}

// Two write into chunks that a third write has had, two read.
template <Flaws F> Result order_of_chunks()
{
	using S = Small<2, 2>;
	Model m = model<S>("pipe.order");
	m.threads = {[] {
		             put<F, S>(1, true);
		             put<F, S>(2, true);
	             },
	             [] { get<F, S>(); }, [] { get<F, S>(); }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		return all_of(rest<S>(), std::array<u64, 2>{1, 2});
	};
	return ck::check(m);
}
// Short ones, once around the queue while a writer looks at an old `tail`.
template <Flaws F> Result order_of_laps()
{
	using S = Small<1, 2>;
	Model m = model<S>("pipe.laps");
	m.threads = {[] { put<F, S>(1, false); },
	             [] {
		             put<F, S>(2, false);
		             put<F, S>(3, false);
	             },
	             [] {
		             get<F, S>();
		             get<F, S>();
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		return all_of(rest<S>(), std::array<u64, 3>{1, 2, 3});
	};
	return ck::check(m);
}

// ---- Sleeping ----------------------------------------------------------------------------------

template <Flaws F, class S> void write_all(u64 who, bool large, bool no_wait = false)
{
	auto q = queue<F, S>();
	End<F> end;
	const std::array<u64, 2> w = words_of(who);
	const std::byte small{static_cast<unsigned char>(who)};
	const Answer a = write(q, end, large ? bytes_of(w) : std::span(&small, 1), no_wait);
	ck::expect(a.said == Said::Bytes || (no_wait && a.said == Said::Again), "a write went wrong");
}
// Until `last` has come or the end; `limit`: its sleeps have one.
template <Flaws F, class S> void read_until(u64 last, bool limit = false)
{
	auto q = queue<F, S>();
	End<F> end{.limit = limit};
	for (;;) {
		std::array<std::byte, 16> to{};
		const Answer a = read(q, end, to, {.one_entry = true});
		ck::expect(a.said == Said::Bytes, "a read went wrong");
		ck::observe(a.bytes);
		if (a.bytes == 0) {
			return;
		}
		got(std::span(to).first(a.bytes));
		if (g_got.word[g_got.count - 1] == last) {
			return;
		}
	}
}

template <Flaws F> Result sleeping()
{
	using S = Small<1, 2>;
	Model m = model<S>("pipe.sleep");
	m.threads = {[] {
		             write_all<F, S>(1, false);
		             write_all<F, S>(2, false);
	             },
	             [] { read_until<F, S>(2); }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		return all_of(rest<S>(), std::array<u64, 2>{1, 2});
	};
	return ck::check(m);
}

// Two chunks, each in a word of its own, and two writers that want both. The second does not wait,
// so if neither got them it is its ring that the first needs.
template <Flaws F> Result two_halves()
{
	using S = Small<2, 128>;
	Model m = model<S>("pipe.two-halves");
	m.reset = [r = m.reset] {
		r();
		constexpr u64 kOne = 1;
		for (std::size_t i = 0; i < 2; i++) {
			std::memcpy(&g_memory[Layout<S>::kFree + i * 8], &kOne, 8);
		}
	};
	m.threads = {[] { write_all<F, S>(1, true); }, [] { write_all<F, S>(2, true, true); }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		return done[0] || rest<S>().count != 0 ? unfinished(done, 1)
		                                       : Why{"it sleeps for ever beside an empty pipe"};
	};
	return ck::check(m);
}

// The writer writes and ends.
template <Flaws F> Result end_of_file()
{
	using S = Small<2, 2>;
	Model m = model<S>("pipe.eof");
	m.threads = {[] {
		             write_all<F, S>(1, true);
		             write_all<F, S>(2, false);
		             ck::kernel_add(kGone);
		             ck::kernel_add(kData); // PEER_GONE wakes the readers
	             },
	             [] { read_until<F, S>(99); }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		return all_of(g_got, std::array<u64, 2>{1, 2});
	};
	return ck::check(m);
}

// ---- pipe.kill ---------------------------------------------------------------------------------

// Another writer goes on, whatever the killed one was at, and nothing is torn or lost.
template <Flaws F> Result killed_writer()
{
	using S = Small<2, 4>;
	Model m = model<S>("pipe.kill");
	m.reset = [r = m.reset] {
		r();
		g_mortal = true;
	};
	m.threads = {[] { write_all<F, S>(1, true); }, [] { ck::kernel_add(kDeath); },
	             [] { write_all<F, S>(2, true); }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done, 1)) {
			return y;
		}
		const Got g = rest<S>();
		return g.count != 0 && all_of(g, std::array<u64, 1>{2}) &&
		               all_of(g, std::array<u64, 2>{1, 2})
		           ? Why{"a write was lost or doubled"}
				   : Why{};
	};
	return ck::check(m);
}
// And what it had written is read, also if it was killed before it rang.
template <Flaws F> Result killed_before_its_ring()
{
	using S = Small<2, 2>;
	Model m = model<S>("pipe.kill-unrung");
	m.timeouts = 2;
	m.reset = [r = m.reset] {
		r();
		g_mortal = true;
	};
	m.threads = {[] { write_all<F, S>(1, true); }, [] { ck::kernel_add(kDeath); },
	             [] { read_until<F, S>(1, true); }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		return done[2] || rest<S>().count == 0 ? Why{} : Why{"what it wrote lies there unread"};
	};
	return ck::check(m);
}

// ---- poll.lost ---------------------------------------------------------------------------------

// libroot's own sleep, on one pipe. The bell's raises are counted: `told_` is what was taken from
// the signal before it was watched, and so whatever is above ends the sleep. No sleep has a limit
// here.
template <kaos::root::RoundFlaws R> class Watching
{
  public:
	static constexpr kaos::root::RoundFlaws round_flaws = R;

	void clear(int bell) { told_ = ck::kernel_load(bell); }
	static bool watch(int) { return true; }
	static void unwatch(int) {}
	void sleep(std::uint64_t) { ck::kernel_wait_above(kData, told_); }
	static std::uint64_t now() { return 0; }

  private:
	std::int64_t told_ = 0;
};

template <kaos::root::RoundFlaws R, class S> void poll_and_read(u64 count)
{
	auto q = queue<Flaws{}, S>();
	for (u64 i = 0; i < count; i++) {
		while (!q.readable()) {
			Watching<R> k;
			constexpr int kBell = kData;
			(void)kaos::root::sleep_a_round(k, &kBell, 1, true, kaos::root::kNoDeadline,
			                                [&] { return q.prepare_wait(Side::Readers); });
		}
		get<Flaws{}, S>();
	}
}
template <kaos::root::RoundFlaws R> Result polling()
{
	using S = Small<2, 2>;
	Model m = model<S>("poll.lost");
	m.threads = {[] {
		             write_all<Flaws{}, S>(1, false);
		             write_all<Flaws{}, S>(2, false);
	             },
	             [] { poll_and_read<R, S>(2); }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		return all_of(g_got, std::array<u64, 2>{1, 2});
	};
	return ck::check(m);
}

using E = Case::Expect;
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const Case kCases[] = {
    {"pipe.order", E::pass, order_of_chunks<Flaws{}>, nullptr, true},
    {"pipe.order.flaw.copy-unproved", E::flaw, order_of_chunks<Flaws{.copy_unproved = true}>,
	 "a write was"},
    {"pipe.laps", E::pass, order_of_laps<Flaws{}>, nullptr, true},
    {"pipe.laps.flaw.no-lap-test", E::flaw, order_of_laps<Flaws{.no_lap_test = true}>,
	 "lost or doubled"},
    {"pipe.sleep", E::pass, sleeping<Flaws{}>, nullptr, true},
    {"pipe.sleep.flaw.no-fence", E::flaw, sleeping<Flaws{.no_fence = true}>, "sleeps for ever"},
    {"pipe.two-halves", E::pass, two_halves<Flaws{}>, nullptr, true},
    {"pipe.two-halves.flaw.gives-back-dumb", E::flaw, two_halves<Flaws{.gives_back_dumb = true}>,
	 "sleeps for ever"},
    {"pipe.eof", E::pass, end_of_file<Flaws{}>, nullptr, true},
    {"pipe.eof.flaw.gone-late", E::flaw, end_of_file<Flaws{.gone_late = true}>, "lost or doubled"},
    {"pipe.kill", E::pass, killed_writer<Flaws{}>, nullptr, true},
    {"pipe.kill.flaw.tail-waits", E::flaw, killed_writer<Flaws{.tail_waits = true}>,
	 "sleeps for ever"},
    {"pipe.kill-unrung", E::pass, killed_before_its_ring<Flaws{}>, nullptr, true},
    {"pipe.kill-unrung.flaw.sleeps-for-ever", E::flaw,
	 killed_before_its_ring<Flaws{.sleeps_for_ever = true}>, "lies there unread"},
    {"poll.lost", E::pass, polling<kaos::root::RoundFlaws{}>, nullptr, true},
    {"poll.lost.flaw.no-second-look", E::flaw,
	 polling<kaos::root::RoundFlaws{.no_second_look = true}>, "sleeps for ever"},
};

} // namespace

int main(int argc, char** argv)
{
	try {
		return kaos::model::run_cases(argc, argv, kCases);
	} catch (...) {
		std::fputs("pipe: an exception ended the run\n", stderr);
		return 2;
	}
}
