// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What demo.cpp and its peer know of each other.
#pragma once

#include "p1.hpp"

namespace p1 {

// The peer's start words, after ringside.hpp's kDoor: an endpoint that the peer serves.
enum DemoWord : u32 { kService = 1 };
// What the peer's service is called with.
enum DemoTag : u64 {
	kAdd,  // the sum of the message's words
	kWork, // word 0: how many ns to work for
	kLeave,
};
inline constexpr u64 kHole = 0x700'0000; // where the peer has nothing mapped
inline constexpr u64 kGift = 0x4B61'4F53;

} // namespace p1
