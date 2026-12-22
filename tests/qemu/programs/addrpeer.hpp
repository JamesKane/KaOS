// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What addr.cpp and the program it shares a memory with (addrpeer.cpp) both know.
#pragma once

#include "p1.hpp"

namespace p1 {

enum AddrWord : u32 { kShared, kRounds }; // the peer's start words: the memory's handle, how often
inline constexpr u32 kTurn = 5;           // the word they take turns by, in the memory's page 1

inline kaos_sysret addr_wait(const u32* w, u32 expected, u64 deadline = 0)
{
	return call(KAOS_SYS_ADDR_WAIT, reinterpret_cast<u64>(w), expected, deadline);
}
inline kaos_sysret addr_wake(const u32* w, u64 count)
{
	return call(KAOS_SYS_ADDR_WAKE, reinterpret_cast<u64>(w), count);
}

// Counts the word up to 2 * rounds, a turn each; this side's are those with `odd`.
inline void take_turns(u32* w, u32 odd, u32 rounds)
{
	for (u32 mine = odd; mine < 2 * rounds; mine += 2) {
		for (u32 v; (v = __atomic_load_n(w, __ATOMIC_ACQUIRE)) != mine;) {
			const u64 s = addr_wait(w, v).status;
			check(s == KAOS_OK || s == KAOS_WOULD_BLOCK, "a wait for a turn");
		}
		__atomic_store_n(w, mine + 1, __ATOMIC_RELEASE);
		check(addr_wake(w, 1).status == KAOS_OK, "a wake for a turn");
	}
}

} // namespace p1
