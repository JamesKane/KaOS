// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A pipe's queue (LLD-10.4 §3.1, §3.2, §4.1): memory that any number of teams share, each of which
// may be killed at any instruction without stopping the others. So there is no lock in it, and
// LLD-10.4 §4.1 is the design that allows the compare-exchange here.
//
//   entry     8 bytes: a short write's bytes, or the first of its chunks; its length; its lap
//   tail      where the next entry goes; any writer moves it on past an entry that is there
//   head      the oldest entry, and how much of it has been read
//   free      a bit for each chunk
//
// THE MEMORY MAY BE HOSTILE. Every index is cut to its field, every length checked, every loop
// over it has an end or goes on only because a word has changed. What a bad peer can spoil is this
// pipe.
//
// THE COPY IS A SEQUENCE LOCK'S. A reader copies before it knows that the entry is its own: the
// exchange on `head` proves it. No fence is needed for that. Each exchange on `head` releases and
// acquires, freeing a chunk releases and taking it acquires: so what a reader copied before an
// exchange that succeeded, it copied before anybody could fill the chunk again
// (tests/genmc/pipe.cpp).
#pragma once

#include "kaos/sync/world.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace kaos::pipe {

using sync::Order;
using u64 = std::uint64_t;

#ifndef KAOS_PIPE_LEAST // tests/genmc/pipe.cpp has one
#define KAOS_PIPE_LEAST constexpr
#endif
KAOS_PIPE_LEAST inline u64 least(u64 a, u64 b)
{
	return a < b ? a : b;
}

// The controls (LLD-10.4 §8), off in every world but a test's.
struct Flaws {
	bool no_lap_test = false;     // an entry of any other lap counts as empty
	bool tail_waits = false;      // a full entry before `tail`: wait for its writer to move it
	bool copy_unproved = false;   // a reader's copy is not checked by the exchange on `head`
	bool no_fence = false;        // after a change, the wait word is read without a fence
	bool gives_back_dumb = false; // chunks given back are not space
	bool length_trusted = false;
	bool gone_late = false;       // end.hpp: `gone` is read after the look
	bool sleeps_for_ever = false; // end.hpp: a sleep without its limit
};
template <class W> consteval Flaws flaws_of()
{
	if constexpr (requires { W::pipe_flaws; }) {
		return W::pipe_flaws;
	} else {
		return Flaws{};
	}
}

// The sizes: the product's, and small ones for the model checker.
struct Standard {
	static constexpr u64 kEntries = 1024, kChunks = 256, kChunkBytes = 256, kWhole = 4096;
	static constexpr std::size_t kLine = 128, kPage = 4096;
};

template <class S> struct Layout {
	static constexpr std::size_t kHeader = 0, kTail = S::kLine, kHead = 2 * S::kLine,
	                             kReadersWait = 3 * S::kLine, kWritersWait = 4 * S::kLine,
	                             kFree = 5 * S::kLine, kNext = 8 * S::kLine;
	static constexpr u64 kFreeWords = (S::kChunks + 63) / 64;
	static constexpr std::size_t up(std::size_t n)
	{
		return (n + S::kPage - 1) / S::kPage * S::kPage;
	}
	static constexpr std::size_t kQueue = up(kNext + S::kChunks * 8);
	static constexpr std::size_t kData = kQueue + up(S::kEntries * 8);
	static constexpr std::size_t kSize = kData + S::kChunks * S::kChunkBytes;
	static_assert(kFree + kFreeWords * 8 <= kNext && S::kLine % 8 == 0 && S::kChunkBytes % 8 == 0);
	static_assert((S::kEntries & (S::kEntries - 1)) == 0 &&
	              S::kWhole <= S::kChunks * S::kChunkBytes);
};
static_assert(Layout<Standard>::kSize == std::size_t{19} * 4096);
static_assert(Layout<Standard>::kNext == 1024 && Layout<Standard>::kFree == 640);

inline constexpr u64 kMagic = 0x5049'504B; // "KPIP"
inline constexpr u64 kVersion = 1;

// An entry's fields.
inline constexpr unsigned kLengthShift = 24, kInlineShift = 37, kLapShift = 38;
inline constexpr u64 kInlineMax = 3, kLapMask = (u64{1} << 26) - 1;
// And those of `head`: what has been read of the entry is below.
inline constexpr unsigned kPositionShift = 16;

enum class Side : std::uint8_t { Readers, Writers };
enum class Outcome : std::uint8_t {
	Done,
	Blocked, // nothing there to read, or no room
	Mark,    // read: an entry of length 0 was taken, a terminal's end-of-file
	Broken,  // the memory is not what a pipe's is
};
struct Moved {
	Outcome outcome = Outcome::Blocked;
	std::size_t bytes = 0;
	bool gave_back = false; // a write that found no room had some: another writer may use it
};

template <class W, class S = Standard>
    requires sync::RingWorld<W> && sync::BitWorld<W>
class Queue
{
  public:
	using L = Layout<S>;
	static constexpr Flaws kFlaws = flaws_of<W>();

	// Fresh memory, all 0, that nobody else has yet.
	static bool format(std::span<std::byte> memory)
	{
		if (memory.size() < L::kSize) {
			return false;
		}
		std::byte* const m = memory.data();
		for (u64 i = 0; i < L::kFreeWords; i++) {
			const u64 left = S::kChunks - i * 64;
			W::store(m + L::kFree + i * 8, left >= 64 ? ~u64{0} : (u64{1} << left) - 1,
			         Order::relaxed);
		}
		W::store(m + L::kHeader + 8, S::kEntries | S::kChunkBytes << 32, Order::relaxed);
		W::store(m + L::kHeader, kMagic | kVersion << 32, Order::release);
		return true;
	}
	static std::optional<Queue> attach(std::span<std::byte> memory)
	{
		if (memory.size() < L::kSize ||
		    W::load(memory.data() + L::kHeader, Order::acquire) != (kMagic | kVersion << 32) ||
		    W::load(memory.data() + L::kHeader + 8, Order::relaxed) !=
		        (S::kEntries | S::kChunkBytes << 32)) {
			return std::nullopt;
		}
		return Queue(memory.data());
	}

	// One entry: at most S::kWhole bytes. `whole`: all that is in `from` or nothing.
	Moved write(std::span<const std::byte> from, bool whole)
	{
		std::size_t n = least(from.size(), S::kWhole);
		if (n == 0) {
			return {.outcome = Outcome::Done};
		}
		if (n <= kInlineMax) {
			u64 bytes = 0;
			for (std::size_t i = 0; i < n; i++) {
				bytes |= u64{std::to_integer<std::uint8_t>(from[i])} << (8 * i);
			}
			const Outcome o = push(bytes | u64{n} << kLengthShift | u64{1} << kInlineShift);
			return {.outcome = o, .bytes = o == Outcome::Done ? n : 0};
		}
		// The queue first: with no entry free the chunks would only be taken from another.
		if (const Spot s = spot(); s.outcome != Outcome::Done) {
			return {.outcome = s.outcome};
		}
		const u64 need = chunks_of(n);
		if (whole && free_chunks() < need) {
			return {};
		}
		Chunks mine;
		take_chunks(mine, need);
		if (mine.count == 0 || (whole && mine.count < need)) {
			return refuse(mine, Outcome::Blocked);
		}
		n = least(n, mine.count * S::kChunkBytes);
		for (u64 i = 0; i < mine.count && i < kPerEntry; i++) {
			const std::size_t at = i * S::kChunkBytes;
			copy_in(mine.at[i], from.subspan(at, least(n - at, S::kChunkBytes)));
			if (i != 0) {
				W::store(next_of(mine.at[i - 1]), mine.at[i], Order::relaxed);
			}
		}
		const Outcome o = push(mine.at[0] | u64{n} << kLengthShift);
		if (o != Outcome::Done) {
			return refuse(mine, o);
		}
		return {.outcome = Outcome::Done, .bytes = n};
	}
	// A terminal's end-of-file: a read of its own that finds nothing.
	Outcome write_mark() { return push(u64{1} << kInlineShift); }

	// `one_entry`: no more than the rest of one. A mark ends what comes before it.
	Moved read(std::span<std::byte> to, bool one_entry)
	{
		Moved all;
		while (all.bytes < to.size()) {
			const Moved m = take(to.subspan(all.bytes), all.bytes == 0);
			if (m.outcome != Outcome::Done) {
				return all.bytes != 0 ? all : m;
			}
			all.outcome = Outcome::Done;
			all.bytes += m.bytes;
			if (one_entry) {
				break;
			}
		}
		return all;
	}

	bool readable() const
	{
		for (;;) {
			const u64 h = W::load(at(L::kHead), Order::acquire);
			if (lap_of(W::load(entry(h >> kPositionShift), Order::acquire)) ==
			    lap(h >> kPositionShift)) {
				return true;
			}
			if (W::load(at(L::kHead), Order::relaxed) == h) {
				return false;
			}
		}
	}
	// Whether a write of `n` bytes would find room now.
	bool writable(std::size_t n = S::kWhole)
	{
		return spot().outcome != Outcome::Blocked &&
		       (n <= kInlineMax || free_chunks() >= chunks_of(least(n, S::kWhole)));
	}

	// Says that somebody of `side` is about to sleep, for a write of `n` bytes. False: do not.
	bool prepare_wait(Side side, std::size_t n = S::kWhole)
	{
		W::store(wait_word(side), 1, Order::relaxed);
		// Pairs with must_ring's: one of the two sees what the other wrote.
		W::fence(Order::seq_cst);
		return side == Side::Readers ? !readable() : !writable(n);
	}
	// After a change that `side` may wait for. True: ring for them.
	bool must_ring(Side side)
	{
		if constexpr (!kFlaws.no_fence) {
			W::fence(Order::seq_cst);
		}
		return W::load(wait_word(side), Order::relaxed) != 0 &&
		       W::exchange(wait_word(side), 0, Order::acq_rel) != 0;
	}
	bool somebody_waits(Side side) const { return W::load(wait_word(side), Order::relaxed) != 0; }

	u64 free_chunks() const
	{
		u64 n = 0;
		for (u64 i = 0; i < L::kFreeWords; i++) {
			n += static_cast<u64>(__builtin_popcountll(W::load(free_word(i), Order::relaxed)));
		}
		return n;
	}

  private:
	static constexpr u64 kPerEntry = S::kWhole / S::kChunkBytes;
	struct Chunks {
		u64 at[kPerEntry] = {};
		u64 count = 0;
	};
	struct Spot {
		Outcome outcome;
		u64 tail, seen;
	};

	explicit Queue(std::byte* memory) : memory_(memory) {}

	std::byte* at(std::size_t offset) const { return memory_ + offset; }
	std::byte* entry(u64 position) const { return at(L::kQueue + position % S::kEntries * 8); }
	std::byte* next_of(u64 chunk) const { return at(L::kNext + chunk * 8); }
	std::byte* free_word(u64 i) const { return at(L::kFree + i * 8); }
	std::byte* wait_word(Side side) const
	{
		return at(side == Side::Readers ? L::kReadersWait : L::kWritersWait);
	}
	static constexpr u64 lap(u64 position) { return (position / S::kEntries + 1) & kLapMask; }
	static constexpr u64 lap_of(u64 entry) { return entry >> kLapShift; }
	static constexpr u64 chunks_of(std::size_t n)
	{
		return (n + S::kChunkBytes - 1) / S::kChunkBytes;
	}

	// Where the next entry goes. Done: `seen` is what lies there, which has been read.
	Spot spot()
	{
		for (;;) {
			const u64 t = W::load(at(L::kTail), Order::acquire);
			const u64 e = W::load(entry(t), Order::acquire);
			if (lap_of(e) ==
			    lap(t)) { // it is there: its writer has not moved `tail`, or never will
				if constexpr (kFlaws.tail_waits) {
					return {.outcome = Outcome::Blocked, .tail = t, .seen = e};
				}
				// Release: who reads the new `tail` finds the entry, or a later one.
				(void)W::cas(at(L::kTail), t, t + 1, Order::acq_rel);
				continue;
			}
			if (!kFlaws.no_lap_test && lap_of(e) != ((lap(t) - 1) & kLapMask)) {
				if (W::load(at(L::kTail), Order::relaxed) == t) {
					return {.outcome = Outcome::Broken, .tail = t, .seen = e};
				}
				continue; // `t` was old
			}
			const u64 head = W::load(at(L::kHead), Order::acquire) >> kPositionShift;
			return {.outcome = t >= head + S::kEntries ? Outcome::Blocked : Outcome::Done,
			        .tail = t,
			        .seen = e};
		}
	}
	Outcome push(u64 fields)
	{
		for (;;) {
			const Spot s = spot();
			if (s.outcome != Outcome::Done) {
				return s.outcome;
			}
			if (W::cas(entry(s.tail), s.seen, fields | lap(s.tail) << kLapShift, Order::acq_rel)) {
				(void)W::cas(at(L::kTail), s.tail, s.tail + 1, Order::acq_rel);
				return Outcome::Done;
			}
		}
	}

	// From the oldest entry. `mark`: one of length 0 may be taken.
	Moved take(std::span<std::byte> to, bool mark)
	{
		for (;;) {
			const u64 h = W::load(at(L::kHead), Order::acquire);
			const u64 position = h >> kPositionShift, done = h & 0xFFFF;
			const u64 e = W::load(entry(position), Order::acquire);
			const auto unchanged = [&] { return W::load(at(L::kHead), Order::relaxed) == h; };
			if (lap_of(e) != lap(position)) {
				if (unchanged()) {
					return {};
				}
				continue;
			}
			const bool within = (e >> kInlineShift & 1) != 0;
			const u64 length = e >> kLengthShift & 0x1FFF;
			if (length == 0 && within && !mark) {
				return {};
			}
			if (!kFlaws.length_trusted &&
			    (length > (within ? kInlineMax : S::kWhole) || (length == 0 && !within) ||
			     (length != 0 && done >= length) || (length == 0 && done != 0))) {
				if (unchanged()) {
					return {.outcome = Outcome::Broken};
				}
				continue;
			}
			const u64 k = least(length - done, to.size());
			Chunks used;
			if (within) {
				for (u64 i = 0; i < k; i++) {
					to[i] = static_cast<std::byte>(e >> (8 * (done + i)) & 0xFF);
				}
			} else {
				copy_out(e & 0xFF, length, done, to.first(k), used);
			}
			const bool finished = done + k == length;
			const u64 now = finished ? (position + 1) << kPositionShift : h + k;
			if constexpr (kFlaws.copy_unproved) {
				if (W::load(at(L::kHead), Order::relaxed) >> kPositionShift > position + 1) {
					continue;
				}
				W::store(at(L::kHead), now, Order::release);
			} else if (!W::cas(at(L::kHead), h, now, Order::acq_rel)) {
				continue; // another reader's: the copy is thrown away
			}
			if (finished && !within) {
				give(used);
			}
			return {.outcome = length == 0 ? Outcome::Mark : Outcome::Done, .bytes = k};
		}
	}

	void copy_in(u64 chunk, std::span<const std::byte> from)
	{
		std::byte* const to = at(L::kData + chunk * S::kChunkBytes);
		const std::size_t whole = from.size() / 8 * 8;
		W::copy(to, from.data(), whole);
		if (whole != from.size()) {
			u64 last = 0;
			__builtin_memcpy(&last, from.data() + whole, from.size() - whole);
			W::store(to + whole, last, Order::relaxed);
		}
	}
	// `to.size()` bytes from `done` on, and which chunks the entry has.
	void copy_out(u64 first, u64 length, u64 done, std::span<std::byte> to, Chunks& used)
	{
		u64 chunk = first % S::kChunks;
		const u64 count = chunks_of(length);
		std::size_t got = 0;
		for (u64 i = 0; i < count && (kFlaws.length_trusted || i < kPerEntry); i++) {
			used.at[used.count++] = chunk;
			const u64 begin = i * S::kChunkBytes, end = begin + S::kChunkBytes;
			u64 from = done + got;
			while (got < to.size() && from >= begin && from < end) {
				const std::byte* const word =
				    at(L::kData + chunk * S::kChunkBytes + (from - begin) / 8 * 8);
				const std::size_t skip = from % 8;
				std::size_t n = to.size() - got;
				if (skip == 0 && n >= 8) { // whole words
					const std::size_t here = end - from;
					n = least(n, here) / 8 * 8;
					W::copy(to.data() + got, word, n);
				} else {
					n = least(n, 8 - skip);
					const u64 value = W::load(word, Order::relaxed) >> (8 * skip);
					__builtin_memcpy(to.data() + got, &value, n);
				}
				got += n;
				from += n;
			}
			if (i + 1 < count) {
				chunk = W::load(next_of(chunk), Order::relaxed) % S::kChunks;
			}
		}
	}

	void take_chunks(Chunks& mine, u64 need)
	{
		for (u64 i = 0; i < L::kFreeWords && mine.count < need; i++) {
			u64 there = W::load(free_word(i), Order::relaxed);
			while (there != 0 && mine.count < need) {
				u64 want = 0;
				for (u64 n = mine.count; n < need && (there & ~want) != 0; n++) {
					want |= (there & ~want) & -(there & ~want);
				}
				// Acquire: what the last reader copied from them is behind it.
				const u64 was = W::fetch_and(free_word(i), ~want, Order::acquire);
				for (u64 got = was & want; got != 0 && mine.count < kPerEntry; got &= got - 1) {
					const u64 chunk = i * 64 + static_cast<u64>(__builtin_ctzll(got));
					mine.at[mine.count++] = chunk < S::kChunks ? chunk : 0;
				}
				there = was & ~want;
			}
		}
	}
	void give(const Chunks& c)
	{
		u64 word = 0, bits = 0;
		for (u64 i = 0; i < c.count && i < kPerEntry; i++) {
			if (bits != 0 && c.at[i] / 64 != word) {
				W::fetch_or(free_word(word), bits, Order::release);
				bits = 0;
			}
			word = c.at[i] / 64;
			bits |= u64{1} << (c.at[i] % 64);
		}
		if (bits != 0) {
			W::fetch_or(free_word(word), bits, Order::release);
		}
	}
	Moved refuse(const Chunks& c, Outcome why)
	{
		give(c);
		return {.outcome = why, .bytes = 0, .gave_back = c.count != 0 && !kFlaws.gives_back_dumb};
	}

	std::byte* memory_;
};

} // namespace kaos::pipe
