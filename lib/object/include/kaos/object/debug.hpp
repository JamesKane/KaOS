// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The debug-build checks (LLD-02.3 §4.16, Athanor's rules 3 to 6 and Ath-D14): what one core
// holds in the step it is running. No pin or lock crosses a step, a block or a wait; at most kP
// pins of one object; locks are taken in rank order (§7.1).
//
// A world that defines debug_core(), debug_max32() and debug_failed() gets them (DebugWorld);
// for every other world the calls below compile to nothing. The kernel's world has them in
// debug builds, with the DebugCore in the core record.
#pragma once

#include "kaos/object/object.hpp"

#include <concepts>
#include <cstdint>

namespace kaos::object {

inline constexpr u32 kDebugStepObjects = 16, kDebugLocks = 6;

struct alignas(64) DebugCore {
	struct Pin {
		u64 object; // the header's address; 0: a free entry
		u32 count;  // pins of it this core holds
		u32 pad;
	};
	struct Lock {
		u64 lock;
		u32 rank;
		u32 pad;
	};
	u32 pins_held, locks_held;
	Pin step[kDebugStepObjects];
	Lock held[kDebugLocks]; // in rank order
};
static_assert(sizeof(DebugCore) == 384);

// debug_failed does not return in the kernel; a host test's may (it records the reason).
template <class W>
concept DebugWorld = requires(u32* p, u32 v, const char* what, const ObjectHeader* o) {
	{ W::debug_core() } -> std::same_as<DebugCore&>;
	{ W::debug_max32(p, v) } -> std::same_as<void>; // one AMO: *p = max(*p, v), unsigned
	{ W::debug_failed(what, o) } -> std::same_as<void>;
};

// §7.1's ranks.
inline constexpr u32 kRankSpace = 10, kRankLife = 20, kRankTable = 30, kRankGraph = 35,
                     kRankObject = 40, kRankDeadline = 50, kRankCore = 60, kRankContext = 85,
                     kRankLeaf = 90;

// Before the world's lock spins, and before its unlock.
template <DebugWorld W> void note_lock(const void* lock, u32 rank)
{
	DebugCore& d = W::debug_core();
	if (d.locks_held != 0 && d.held[d.locks_held - 1].rank >= rank) {
		W::debug_failed("a lock taken out of rank order", nullptr);
		return;
	}
	if (d.locks_held == kDebugLocks) {
		W::debug_failed("too many locks held", nullptr);
		return;
	}
	d.held[d.locks_held++] = {reinterpret_cast<u64>(lock), rank, 0};
}
template <DebugWorld W> void note_unlock(const void* lock)
{
	DebugCore& d = W::debug_core();
	for (u32 i = d.locks_held; i-- > 0;) {
		if (d.held[i].lock == reinterpret_cast<u64>(lock)) {
			for (u32 j = i + 1; j < d.locks_held; j++) {
				d.held[j - 1] = d.held[j];
			}
			d.locks_held--;
			return;
		}
	}
	W::debug_failed("an unlock of a lock this core does not hold", nullptr);
}

// A lock with its rank, for a world that ranks them; the world's plain lock otherwise.
template <class W> void lock_ranked(void* p, u32 rank)
{
	if constexpr (requires { W::lock(p, rank); }) {
		W::lock(p, rank);
	} else {
		W::lock(p);
	}
}

// A pin was granted: `pins` counts it and every other core's. While an object lives its flags
// are 0, so the greatest meta word is the one with the most pins.
template <DebugWorld W> void note_pin(ObjectHeader& o, u8 kind, u64 pins)
{
	DebugCore& d = W::debug_core();
	d.pins_held++;
	W::debug_max32(&o.meta, make_meta(kind, 0) | u32(pins > 0xFFFF ? 0xFFFF : pins) << 16);
	DebugCore::Pin* entry = nullptr;
	for (DebugCore::Pin& p : d.step) {
		if (p.object == reinterpret_cast<u64>(&o)) {
			entry = &p;
			break;
		}
		if (p.object == 0 && entry == nullptr) {
			entry = &p;
		}
	}
	if (entry == nullptr) {
		W::debug_failed("a step pins more than 16 objects", &o);
		return;
	}
	entry->object = reinterpret_cast<u64>(&o);
	if (++entry->count > kP) {
		W::debug_failed("more than kP pins of one object in a step", &o);
	}
}
template <DebugWorld W> void note_unpin(const ObjectHeader& o)
{
	DebugCore& d = W::debug_core();
	for (DebugCore::Pin& p : d.step) {
		if (p.object == reinterpret_cast<u64>(&o)) {
			d.pins_held--;
			if (--p.count == 0) {
				p.object = 0;
			}
			return;
		}
	}
	W::debug_failed("an unpin of an object this core has not pinned", &o);
}

// Rules 3 to 5: at every return to user mode and restart, before a block, and on entry to a wait.
template <class W> void step_end()
{
	if constexpr (DebugWorld<W>) {
		const DebugCore& d = W::debug_core();
		if (d.pins_held != 0) {
			for (const DebugCore::Pin& p : d.step) {
				if (p.object != 0) {
					W::debug_failed("a pin crosses a step",
					                reinterpret_cast<const ObjectHeader*>(p.object));
					return;
				}
			}
		}
		if (d.locks_held != 0) {
			W::debug_failed("a lock crosses a step", nullptr);
		}
	}
}

} // namespace kaos::object
