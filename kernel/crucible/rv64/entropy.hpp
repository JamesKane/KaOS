// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Entropy at boot (HLD-01 §4.12, LLD-01.6 §4.13): the seed CSR, the devicetree's rng-seed and
// the timer's jitter, hashed into one 32-byte key. Everything handed out is the BLAKE3 of the
// key and a label, so nothing handed out says anything about the rest.
#pragma once

#include "layout.hpp"

#include <kaos/abi/start.h>

namespace kaos::boot {
struct BootFacts;
class Report;
} // namespace kaos::boot

namespace kaos::crucible {

struct Entropy {
	u32 credited; // bytes, from sources HLD-01 §4.12 credits
	u32 sources;  // KAOS_ENTROPY_*
};
inline constexpr u32 kCreditedSeed = 32; // bytes that make a credited seed

// Step 11, on the boot hart: gathers, wipes rng-seed in the facts, corrects `zkr` there by the
// probe, and adds the report's ENTROPY entry.
void entropy_gather(boot::BootFacts& f, boot::Report& report);
const Entropy& entropy();

uptr entropy_canary();
u64 entropy_wait_secret(); // what the address waits' buckets are hashed with (LLD-02.9 §4.7)
// The first program's seed; the key is wiped after it (LLD-02.1 §4.8: no copy is kept).
void entropy_hand_over(kaos_entropy_page& page);

} // namespace kaos::crucible
