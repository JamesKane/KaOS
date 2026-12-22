// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the server (ipc.cpp) and its callers (ipcpeer.cpp) say to each other.
#pragma once

#include "p1.hpp"

#include <kaos/abi/ipc.h>

namespace p1 {

enum Tag : u64 { // the low byte; the round is above it, and the answer has the same tag
	kEcho,       // the same words inverted, and the same capabilities, back
	kDrop,       // the token closed unanswered
	kBye,        // the caller has no more to say
};
// A caller's start words.
enum Word : u32 { kEndpoint, kNumber, kRounds };

// Message sizes, round by round.
struct Shape {
	u32 words, caps;
};
inline constexpr Shape kShapes[] = {{0, 0}, {8, 0}, {32, 3}, {1, 1}, {32, 0}};
inline Shape shape(u64 round)
{
	return kShapes[round % (sizeof(kShapes) / sizeof(kShapes[0]))];
}
constexpr u64 word(u64 who, u64 round, u32 i)
{
	return i == 0 ? who << 32 | round : (who << 40 | round << 8 | i) * 0x9E37'79B9'7F4A'7C15;
}
inline volatile u64* words(u64 page)
{
	return reinterpret_cast<volatile u64*>(page);
}

} // namespace p1
