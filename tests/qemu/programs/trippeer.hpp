// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the client of the round trips (trips.cpp) and its server (trippeer.cpp) say to each other.
#pragma once

#include "p1.hpp"

#include <kaos/abi/ipc.h>

namespace p1 {

enum TripTag : u64 {
	kTrip,  // back with what it came with
	kClose, // the capabilities of the trips since the last one are closed; an empty answer
	kEnd,   // the server exits when it has answered
};
inline constexpr u32 kDoor = 0; // the server's start word: the endpoint, with REPLY
// Trips with capabilities between two kClose.
inline constexpr u32 kBatch = 64;

} // namespace p1
