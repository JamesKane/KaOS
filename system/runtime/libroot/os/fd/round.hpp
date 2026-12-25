// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// One sleep on pipes, for read, write and poll (LLD-10.4 §4.4, §4.6). What the kernel does is
// `K`'s, so that the model checker runs this as it is:
//
//   clear(source)     takes a bit that a signal still has from before
//   watch(source)     from now on it can end the sleep; false: it has too many watchers
//   unwatch(source)
//   sleep(deadline)   until one of them has something, or the deadline
//   now()
//
// The order is all: watch, say that somebody waits, LOOK, sleep. What came before the look is seen
// by it, and what comes after it finds the word set, and rings for a source that is watched.
#pragma once

#include <stdint.h>

namespace kaos::root {

inline constexpr uint64_t kNoDeadline = UINT64_MAX;
// A team may be killed between its change and its ring (LLD-10.4 §4.1): so nobody sleeps longer.
inline constexpr uint64_t kSleepMostNs = 1'000'000'000;
// What cannot be watched is looked at this often.
inline constexpr uint64_t kSleepUnwatchedNs = 10'000'000;

struct RoundFlaws {
	bool no_second_look = false;
};
template <class K> consteval RoundFlaws round_flaws_of()
{
	if constexpr (requires { K::round_flaws; }) {
		return K::round_flaws;
	} else {
		return RoundFlaws{};
	}
}

// `nothing_yet()` sets the wait words, and looks: true if there is still nothing. False: the
// deadline came.
template <class K, class Source, class Look>
bool sleep_a_round(K& k, const Source* sources, uint32_t count, bool all, uint64_t deadline,
                   Look&& nothing_yet)
{
	uint32_t watched = 0;
	for (; watched < count; watched++) {
		k.clear(sources[watched]);
		if (!k.watch(sources[watched])) {
			all = false;
			break;
		}
	}
	bool more = true;
	if (nothing_yet() || round_flaws_of<K>().no_second_look) {
		const uint64_t now = k.now();
		const uint64_t most = !all ? kSleepUnwatchedNs : count != 0 ? kSleepMostNs : kNoDeadline;
		const uint64_t until = most < kNoDeadline - now ? now + most : kNoDeadline;
		k.sleep(until < deadline ? until : deadline);
		more = k.now() < deadline;
	}
	for (uint32_t i = 0; i < watched; i++) {
		k.unwatch(sources[i]);
	}
	return more;
}

} // namespace kaos::root
