// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What debug.cpp and those it debugs, debugpeer.cpp, know of each other.
#pragma once

#include "p1.hpp"

#include <kaos/abi/ipc.h>

namespace p1 {

// A peer's start words.
enum DebugWord : u32 { kPart, kService };
enum class Part : u64 {
	Hung,    // every thread in a call that nobody takes
	Faulter, // faults, one after another, and says what became of each
	Lone,    // faults, with nobody to hear of it
	Sleeper, // sleeps while State::word is 0, and calls with what that sleep returned
	Storm,   // threads that count, and threads that call
};
// What it calls its service with.
enum DebugTag : u64 {
	kHello, // word 0: where its State is
	kSlept, // word 0: a status
	kEcho,  // answered with one more: the tags from here on
};
inline constexpr u32 kWorkers = 4;       // of Storm: the even ones count, the odd ones call
inline constexpr u32 kHung = 4;          // of Hung, besides the first thread
inline constexpr u64 kHole = 0x700'0000; // where Faulter has nothing mapped
inline constexpr u64 kFilled = 0xF111ED, kSkipped = 0x5419, kEdited = 0xED17ED;

struct State {
	u64 word; // its first half is what Sleeper sleeps on
	u64 over; // Storm: set by the debugger
	u64 count[kWorkers];
};

} // namespace p1
