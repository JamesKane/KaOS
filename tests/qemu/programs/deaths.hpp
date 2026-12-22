// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What deaths.cpp says to its peers, deathspeer.cpp: one program with a part to play.
#pragma once

#include "ringside.hpp"

namespace p1 {

// A peer's start words; the first is ringside.hpp's kDoor.
enum DeathWord : u32 { kPart = kDoor + 1, kService, kReady };
enum class Part : u64 {
	Server, // takes one call of kService, says so to kReady, and never answers either
	Client, // calls kService once; its exit code is the call's status
	Filler, // trades halves of a pair of rings, fills its own, and reads nothing
};

} // namespace p1
