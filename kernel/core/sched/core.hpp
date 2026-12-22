// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The scheduler's part of the core record (LLD-02.5 §3.5): offsets 128 to 1919. The asserts give
// the record's offsets.
#pragma once

#include "slots.hpp"

namespace kaos::core::sched {

inline constexpr uint32_t kCoreIdle = 1 << 0; // cflags

enum class Ahead : uint32_t { No, Yes, Queued }; // Queued: and it is ready to run

struct alignas(64) SchedCore {
	struct Fifo {
		Idx head, tail;
	};
	uint32_t core_lock; // rank 60
	uint8_t pad0[60];
	// Under core_lock. nr_queued and cflags are also read without it, as hints.
	uint64_t fixed_map[3]; // bit p - 80: level p has a thread
	Idx ts_root;
	uint32_t ts_count;
	uint64_t ts_min_vtime;
	Fifo idle_q;
	uint32_t nr_queued;
	Idx dl_root; // P2
	Idx reclaim_thread;
	uint32_t class_id;
	Fifo fixed_q[kFixedLevels];
	uint32_t deadline_lock; // rank 50
	Idx timer_root;         // under it, as the next two; timer references, not arena indices
	uint64_t timer_min;     // kNever if empty; its own core reads it without the lock
	uint64_t timer_count;
	uint8_t pad1[40];
	uint64_t slice_end;    // its own core's
	uint32_t need_resched; // its own core's
	Ahead reclaim_ahead;   // under core_lock: the reclaim thread goes before all others (§4.8)
	uint32_t cflags;
	uint32_t running_key;  // band << 24 | priority << 8 of what runs; 0: idle
	uint64_t kick_pending; // atomic
	uint64_t run_start;    // ns: when the running thread was picked
	uint64_t idle_since;
	uint64_t run_vtime;  // the running thread's when it was picked
	uint32_t run_weight; // its weight, in band T; else 0
	uint32_t reserved1;
	Idx reap_head, reap_tail; // domains whose reap has a step to do: its own core's (reap.hpp)
	uint8_t reclaim[120];
};
inline constexpr uint32_t kSchedCoreOffset = 128;
static_assert(sizeof(SchedCore) == 1792);
static_assert(offsetof(SchedCore, fixed_map) == 192 - 128 &&
              offsetof(SchedCore, ts_root) == 216 - 128 &&
              offsetof(SchedCore, ts_min_vtime) == 224 - 128 &&
              offsetof(SchedCore, idle_q) == 232 - 128 &&
              offsetof(SchedCore, nr_queued) == 240 - 128 &&
              offsetof(SchedCore, class_id) == 252 - 128 &&
              offsetof(SchedCore, fixed_q) == 256 - 128);
static_assert(offsetof(SchedCore, deadline_lock) == 1664 - 128 &&
              offsetof(SchedCore, timer_min) == 1672 - 128 &&
              offsetof(SchedCore, slice_end) == 1728 - 128 &&
              offsetof(SchedCore, need_resched) == 1736 - 128 &&
              offsetof(SchedCore, cflags) == 1744 - 128 &&
              offsetof(SchedCore, kick_pending) == 1752 - 128 &&
              offsetof(SchedCore, run_start) == 1760 - 128 &&
              offsetof(SchedCore, run_vtime) == 1776 - 128 &&
              offsetof(SchedCore, reap_head) == 1792 - 128);

} // namespace kaos::core::sched
