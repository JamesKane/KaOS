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

// ---- LLD-02.2 §3.4 ----------------------------------------------------------------------------
enum class IpcState : uint8_t {
	Idle,
	CallQueued,  // on an endpoint's list of callers
	Taking,      // off it, the receiver's to deliver
	CallTaken,   // on its own reply token
	Replying,    // off that, the replier's to complete
	RecvWaiting, // on an endpoint's stack of receivers
	Delivering,  // off it, the caller's to fill
};
// What the kernel asked for a thread (§4.11); 0: the thread's own call.
enum class KCall : uint8_t { None, Fault, Page };
inline constexpr uint32_t kKCalls = 3;
struct IpcCap {        // a capability in flight: a reference by name, and a side count if `counted`
	uint64_t gen_kind; // generation | kind << 48 | counted << 56
	uint32_t index;
	uint32_t rights;
};
struct IpcThread {
	WaitRecord wait; // ipc_state is an IpcState
	uint32_t ep_index;
	uint32_t reserve_count; // slots of its domain's table held
	uint64_t ep_gen;
	uint64_t badge;
	uint64_t tag;
	uint64_t meta;
	uint64_t deadline;
	uint64_t token_gen;
	IpcCap caps[3];
	uint32_t reserve[4];
	uint64_t kmsg[8];
	uint64_t msg_pfn;   // the frame of its message page, 0: none
	uint32_t caps_held; // of `caps`: the call's, until it is taken
	uint32_t reserved0;
	// Paged memory's (LLD-02.4 §4.17), as ipc/paging.hpp has them.
	uint64_t page_asked; // the last page asked for, and whether it was refused
	uint64_t copy_wants; // a page a call's copy needs, and how; 0: none
	uint64_t reserved[1];
};
static_assert(sizeof(IpcCap) == 16 && sizeof(IpcThread) == 256);
static_assert(offsetof(IpcThread, ep_index) == 2080 - 2048 &&
              offsetof(IpcThread, caps) == 2136 - 2048 &&
              offsetof(IpcThread, reserve) == 2184 - 2048 &&
              offsetof(IpcThread, msg_pfn) == 2264 - 2048);

inline IpcThread& ipc_of(uint64_t ctx_va)
{
	return *reinterpret_cast<IpcThread*>(ctx_va + 2048);
}
inline IpcThread& ipc_of(ThreadSlot& t)
{
	return ipc_of(t.ctx_va);
}
inline WaitRecord& wait_record(ThreadSlot& t)
{
	return *reinterpret_cast<WaitRecord*>(t.ctx_va + 2048);
}

inline constexpr uint8_t kQueueAddress = 0xF0; // an address-wait bucket; else the object's kind
constexpr uint64_t queue_ref(uint8_t kind, Idx index)
{
	return uint64_t{kind} << 56 | index;
}

// Which waits an unlink may end: a kill any, a stop only one whose call can be made again.
enum class Ends : uint8_t { Any, Restartable };

// The owner's side of its queues, called with no lock held. `ref` is what the thread's record said,
// of this owner's kind: the thread may be on another's queue by now, so the record is looked at
// again under the lock of `ref`'s queue, and only compared with it.
struct QueueOps {
	// The deadline of wait `serial` passed: under the queue's lock, if the serial still stands,
	// ends the wait with TIMED_OUT, then wakes the thread.
	void (*expire)(ThreadSlot&, uint64_t ref, uint64_t serial) = nullptr;
	// The thread is being killed or stopped: under the queue's lock, takes it off if it is still
	// there and its wait is one that `Ends` allows. True: the caller wakes it. False: whoever took
	// it off does.
	bool (*unlink)(ThreadSlot&, uint64_t ref, Ends) = nullptr;
	// The lock of the queue `ref` names (rank 40): whoever holds it, and finds the thread's record
	// still names the queue, may look at the thread's frame (K.59).
	uint32_t& (*lock)(uint64_t ref) = nullptr;
};
// Under the queue's lock.
inline bool may_end(ThreadSlot& t, Ends ends)
{
	return ends == Ends::Any || wait_record(t).wait_kind == WaitKind::Restartable;
}

} // namespace kaos::core::sched
