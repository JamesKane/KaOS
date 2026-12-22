// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The wait record (LLD-02.5 §3.6, §4.11; LLD-02.2 §3.4): which queue a thread waits on. It is in
// the thread's context frame, and every queue's owner writes it, under that queue's lock.
#pragma once

#include "slots.hpp"

#include <kaos/sync/world.hpp>

namespace kaos::core::sched {

struct WaitRecord { // at 2048 of the context frame; the rest of LLD-02.2 §3.4 follows
	uint8_t ipc_state;
	WaitKind wait_kind;
	uint8_t kcall;
	uint8_t flags;
	uint32_t q_next;
	uint64_t blocked_ref; // kind << 56 | the queue object's index; 0: on no queue
	uint64_t blocked_gen;
	uint64_t wait_serial; // raised at every join and every leave
};
static_assert(sizeof(WaitRecord) == 32 && offsetof(WaitRecord, blocked_ref) == 2056 - 2048 &&
              offsetof(WaitRecord, wait_serial) == 2072 - 2048);

inline WaitRecord& wait_record(ThreadSlot& t)
{
	return *reinterpret_cast<WaitRecord*>(t.ctx_va + 2048);
}

inline constexpr uint8_t kQueueAddress = 0xF0; // an address-wait bucket; else the object's kind
constexpr uint64_t queue_ref(uint8_t kind, Idx index)
{
	return uint64_t{kind} << 56 | index;
}

// The owner's side of its queues, called with no lock held.
struct QueueOps {
	// The deadline of wait `serial` passed: under the queue's lock, if the serial still stands,
	// ends the wait with TIMED_OUT, then wakes the thread.
	void (*expire)(ThreadSlot&, uint64_t serial) = nullptr;
	// The thread is being killed: under the queue's lock, takes it off if it is still there.
	// True: the caller wakes it. False: whoever took it off does.
	bool (*unlink)(ThreadSlot&) = nullptr;
};

} // namespace kaos::core::sched
