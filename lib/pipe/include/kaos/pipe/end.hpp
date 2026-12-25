// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Reading from a pipe and writing to it until there is something to answer (LLD-10.4 §4.2 to §4.4):
// when to sleep, when to ring, and when the other side has gone. What the kernel does is `E`'s, so
// that the model checker runs this as it is:
//
//   gone()               it was heard that nobody holds the other end any more; it stays so
//   peer_gone_now()      asks, without a wait
//   ring(side)           wakes whoever of `side` sleeps
//   sleep(side, look)    unless look() is false: until a ring, the end of the other side, or a
//   limit
//
// EVERY SLEEP HAS A LIMIT: a team may be killed between what it changed and its ring.
#pragma once

#include "kaos/pipe/queue.hpp"

namespace kaos::pipe {

enum class Slept : std::uint8_t { Woken, TimeOver, Interrupted };
enum class Said : std::uint8_t {
	Bytes,       // also none: end-of-file
	Again,       // it would have to wait
	Gone,        // a write that nobody will read
	Interrupted, //
	Broken,
};
struct Answer {
	Said said = Said::Bytes;
	std::size_t bytes = 0;
};

struct ReadHow {
	bool no_wait = false;
	bool one_entry = false; // a terminal's: a read ends where an entry does, and at a mark
};

template <class W, class S, class E>
Answer read(Queue<W, S>& queue, E& end, std::span<std::byte> to, ReadHow how = {})
{
	if (to.empty()) {
		return {};
	}
	for (;;) {
		// Before the look: the last bytes may come between the two, and then the end.
		bool ended = !flaws_of<W>().gone_late && end.gone();
		const Moved m = queue.read(to, how.one_entry);
		if constexpr (flaws_of<W>().gone_late) {
			ended = end.gone();
		}
		if (m.outcome == Outcome::Done || m.outcome == Outcome::Mark) {
			if (queue.must_ring(Side::Writers)) {
				end.ring(Side::Writers);
			}
			if (m.outcome == Outcome::Mark && !how.one_entry) {
				continue; // no pipe has one: some peer's joke
			}
			return {.said = Said::Bytes, .bytes = m.bytes};
		}
		if (m.outcome == Outcome::Broken) {
			return {.said = Said::Broken};
		}
		if (ended) {
			return {};
		}
		if (how.no_wait) {
			if (end.peer_gone_now()) {
				continue;
			}
			return {.said = Said::Again};
		}
		if (end.sleep(Side::Readers, [&] { return queue.prepare_wait(Side::Readers); }) ==
		    Slept::Interrupted) {
			return {.said = Said::Interrupted};
		}
	}
}

// Up to S::kWhole bytes are written whole, and never mixed with another's. What has been written
// before something went wrong is the answer, and the next call says what it was; but that nobody
// is there to read any more is said at once.
template <class W, class S, class E>
Answer write(Queue<W, S>& queue, E& end, std::span<const std::byte> from, bool no_wait = false)
{
	const bool whole = from.size() <= S::kWhole;
	std::size_t done = 0;
	const auto stop = [&](Said why) {
		return Answer{.said = done != 0 ? Said::Bytes : why, .bytes = done};
	};
	// Chunks die with the teams that are killed while they fill them: when all have, no reader
	// will ever make room.
	int hopeless = 0;
	while (done < from.size()) {
		// A reader that sleeps is there. Any other is busy, or gone.
		if (end.gone() || (!queue.somebody_waits(Side::Readers) && end.peer_gone_now())) {
			return {.said = Said::Gone, .bytes = done}; // some may lie there for nobody
		}
		const Moved m = queue.write(from.subspan(done), whole);
		if (m.outcome == Outcome::Done) {
			hopeless = 0;
			done += m.bytes;
			if (queue.must_ring(Side::Readers)) {
				end.ring(Side::Readers);
			}
			continue;
		}
		if (m.outcome == Outcome::Broken) {
			return stop(Said::Broken);
		}
		if (m.gave_back && queue.must_ring(Side::Writers)) {
			end.ring(Side::Writers);
		}
		if (no_wait) {
			return stop(Said::Again);
		}
		const std::size_t left = whole ? from.size() - done : 1;
		const Slept s =
		    end.sleep(Side::Writers, [&] { return queue.prepare_wait(Side::Writers, left); });
		if (s == Slept::Interrupted) {
			return stop(Said::Interrupted);
		}
		if (s == Slept::TimeOver && !queue.readable() && !queue.writable(left)) {
			if (++hopeless == 2) {
				return stop(Said::Broken);
			}
		} else {
			hopeless = 0;
		}
	}
	return {.said = Said::Bytes, .bytes = done};
}

} // namespace kaos::pipe
