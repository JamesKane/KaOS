// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The scheduler's types and slots (LLD-02.5 §2, §3.1-§3.4): the constants, the tree link, the
// `Thread` slot and the `Sched_Context` slot, at the offsets the document fixes. Fields read by
// other cores are touched through the world; the rest belong to the lock or core the document
// names.
#pragma once

#include <cstddef>
#include <cstdint>
#include <kaos/abi/calls.h>
#include <kaos/abi/structs.h>
#include <kaos/object/object.hpp>

namespace kaos::core::sched {

using kaos::object::ObjectHeader;
using std::int64_t;
using std::uint16_t;
using std::uint32_t;
using std::uint64_t;
using std::uint8_t;

using Idx = uint32_t;           // an arena index
inline constexpr Idx kNull = 0; // no arena gives out index 0, so a zeroed record has no links

// ---- §2 --------------------------------------------------------------------------------------
inline constexpr uint32_t kPrioMax = 255;
inline constexpr uint32_t kIdlePrio = 0;
inline constexpr uint32_t kTsPrioMax = 79;
inline constexpr uint32_t kFixedPrioMin = 80;
inline constexpr uint32_t kRtPrioMin = 192;
inline constexpr uint32_t kLendCap = 191;
inline constexpr uint32_t kFixedLevels = kPrioMax - kFixedPrioMin + 1;
inline constexpr uint32_t kReclaimPrio = 191;
inline constexpr uint64_t kReclaimBudget = 500'000, kReclaimPeriod = 10'000'000; // ns: 5 %
inline constexpr uint64_t kQuantumDefault = 4'000'000;
inline constexpr uint64_t kQuantumMin = 100'000;
inline constexpr uint64_t kPeriodMin = 1'000'000;
inline constexpr uint64_t kBudgetMax = (uint64_t{1} << 48) - 1;
inline constexpr uint32_t kWeightRef = 1024;
inline constexpr uint64_t kWakeGran = 1'000'000;
inline constexpr uint64_t kSleepBonus = 2'000'000;
inline constexpr uint64_t kLagMax = 8'000'000;
inline constexpr uint32_t kThrottleScan = 16;
inline constexpr uint32_t kRefillBatch = 16;
inline constexpr uint32_t kTimerBatch = 16;
inline constexpr uint32_t kThreadNameMax = 32;
static_assert(kFixedLevels == 176);

enum class Kind : uint8_t {
	Fixed = KAOS_SCHED_FIXED,
	Timeshare = KAOS_SCHED_TIMESHARE,
	Deadline = KAOS_SCHED_DEADLINE,
};
enum class State : uint8_t {
	Created = KAOS_THREAD_CREATED,
	Ready = KAOS_THREAD_READY,
	Running = KAOS_THREAD_RUNNING,
	Blocked = KAOS_THREAD_BLOCKED,
	Parked = KAOS_THREAD_PARKED,
	Exited = KAOS_THREAD_EXITED,
	Throttled = 6, // internal: reported as Ready
};
enum class WaitKind : uint8_t {
	None = KAOS_WAIT_NONE,
	Restartable = KAOS_WAIT_RESTARTABLE,
	Committed = KAOS_WAIT_COMMITTED,
};
enum class Band : uint8_t { I = 0, T = 1, F = 2, D = 3 };

constexpr Band band_of(Kind kind, uint32_t priority)
{
	switch (kind) {
	case Kind::Fixed:
		return Band::F;
	case Kind::Deadline:
		return Band::D;
	case Kind::Timeshare:
		break;
	}
	return priority == kIdlePrio ? Band::I : Band::T;
}

// w(p) = round(1024 * 2^((p - 37) / 8)) for p in 1-79: eight levels double the share.
struct Weights {
	uint32_t w[kTsPrioMax + 1];
};
consteval Weights make_weights()
{
	constexpr double kEighth[8] = {1.0,
	                               1.0905077326652577,
	                               1.189207115002721,
	                               1.2968395546510096,
	                               1.4142135623730951,
	                               1.5422108254079408,
	                               1.681792830507429,
	                               1.8340080864093424};
	Weights t{};
	for (uint32_t p = 1; p <= kTsPrioMax; p++) {
		const uint32_t up = p + 3; // (p - 37) / 8 = (p + 3) / 8 - 5
		double v = double(kWeightRef) / 32 * kEighth[up % 8];
		for (uint32_t i = 0; i < up / 8; i++) {
			v *= 2;
		}
		t.w[p] = uint32_t(v + 0.5); // NOLINT(bugprone-incorrect-roundings): v > 0, consteval
	}
	return t;
}
inline constexpr Weights kWeights = make_weights();
static_assert(kWeights.w[1] == 45 && kWeights.w[37] == 1024 && kWeights.w[57] == 5793 &&
              kWeights.w[79] == 38'968);

// ---- §3.1 ------------------------------------------------------------------------------------
struct RbLink { // indices into one arena; the colour is bit 31 of parent_colour
	uint32_t left, right, parent_colour;
};
static_assert(sizeof(RbLink) == 12);

// A timer in an object that is neither a thread nor a context (LLD-02.5 §3.7).
struct KTimer {
	std::uint64_t expiry;
	RbLink link;
	std::uint8_t armed;
	std::uint8_t reserved;
	std::uint16_t core; // whose tree it is in
};
static_assert(sizeof(KTimer) == 24);

// ---- §3.2 ------------------------------------------------------------------------------------
// Each group of flags is written under one lock, or never again.
inline constexpr uint8_t kOnCore = 1 << 0, kWokenEarly = 1 << 1,
                         kOnRq = 1 << 2;    // sflags2: the core lock of `core`
inline constexpr uint16_t kNoCore = 0xFFFF; // `core`: between its waker and a queue
inline constexpr uint8_t kKernelThread = 1 << 1, kPinned = 1 << 2; // tflags: at creation
inline constexpr uint32_t kDying = 1 << 0, kStopPending = 1 << 1;  // orders: atomic
inline constexpr uint32_t kStopMax = 65'535;                       // stop_count

// What a thread's call that goes by steps has begun (LLD-02.4 §4.7, §4.10, §4.15), for its next
// entry and for whoever clears up if there is none.
enum class StepKind : uint8_t {
	None,
	Create,  // a Memory that only the thread names
	Operate, // the step operation of a Memory
	MapFill, // a mapping whose entries are being filled
	MapUndo, // one that could not be
	Attach,  // pages lent to a Stream (LLD-02.6 §4.7); step_cursor: the attachment
	Detach,  // and taken back
};

struct alignas(64) ThreadSlot {
	ObjectHeader header;
	uint64_t ctx_va; // the 4 KiB context frame (LLD-01.2 §3.3)
	Idx domain;      // 0: a kernel thread
	Idx sched;
	State state;
	uint8_t sflags2;
	Band band;
	uint8_t tflags;
	uint16_t core;
	uint16_t timer_core;
	uint32_t stop_count; // under the thread lock; kStopPending while it is not 0
	uint8_t base_prio;
	uint8_t eff_prio;
	uint8_t reserved0;
	uint8_t exit_kind; // crucible::ExitKind for the next return
	uint64_t vtime;
	int64_t lag;
	Idx rq_next;
	Idx rq_prev;
	RbLink rq_link;
	uint32_t kfn;
	uint64_t timer_expiry;
	RbLink timer_link;
	uint8_t timer_kind; // 0: not in a timer tree
	uint8_t reserved1[3];
	uint64_t timer_serial;
	Idx bind_next;   // sched BIND: the context from the next enqueue on; atomic, holds a reference
	uint32_t orders; // kDying, kStopPending: set under the thread lock, read anywhere
	Idx queue_next;
	Idx queue_prev;
	uint64_t wait_cookie;
	uint64_t cpu_time_ns;
	uint64_t run_start;
	uint64_t slice_epoch_left;
	int64_t exit_code;
	uint64_t exit_word;
	char name[kThreadNameMax];
	uint32_t lock; // the thread lock, rank 40
	Idx throttle_next;
	uint64_t lend_from;
	uint8_t debug[64]; // LLD-02.7 §3.1, P2
	RbLink wait_rb;    // P2: a timeline's waiters
	uint32_t reserved5;
	uint64_t wait_key2;   // LLD-02.9 §3.6; the address waits' (wait/addr.hpp)
	uint64_t wait_result; // its place in a bucket's order, 0: in none
	Idx domain_next;      // the domain's threads that have not exited, under its life lock
	Idx domain_prev;
	uint64_t quantum_left; // a preempted Fixed thread's: the rest of its turn
	uint64_t left_at;      // ns: when it last left a core to wait
	uint64_t step_cursor; // a call that goes by steps (LLD-02.4 §4.7): where it is, 0: at its first
	uint64_t step_gen;    // the object it is about; a mapping's: its address
	uint32_t step_index;  // of that object
	StepKind step_kind;
	uint8_t reserved3[91];
	uint8_t reserved4[512]; // LLD-02.2, LLD-02.4
};
static_assert(sizeof(ThreadSlot) == 1024);
static_assert(offsetof(ThreadSlot, ctx_va) == 64 && offsetof(ThreadSlot, domain) == 72 &&
              offsetof(ThreadSlot, sched) == 76 && offsetof(ThreadSlot, state) == 80 &&
              offsetof(ThreadSlot, tflags) == 83 && offsetof(ThreadSlot, core) == 84 &&
              offsetof(ThreadSlot, stop_count) == 88 && offsetof(ThreadSlot, exit_kind) == 95);
static_assert(offsetof(ThreadSlot, vtime) == 96 && offsetof(ThreadSlot, rq_next) == 112 &&
              offsetof(ThreadSlot, rq_link) == 120 && offsetof(ThreadSlot, kfn) == 132 &&
              offsetof(ThreadSlot, timer_expiry) == 136 &&
              offsetof(ThreadSlot, timer_link) == 144 && offsetof(ThreadSlot, timer_kind) == 156 &&
              offsetof(ThreadSlot, timer_serial) == 160);
static_assert(offsetof(ThreadSlot, queue_next) == 176 && offsetof(ThreadSlot, wait_cookie) == 184 &&
              offsetof(ThreadSlot, cpu_time_ns) == 192 && offsetof(ThreadSlot, run_start) == 200 &&
              offsetof(ThreadSlot, slice_epoch_left) == 208 &&
              offsetof(ThreadSlot, exit_code) == 216 && offsetof(ThreadSlot, exit_word) == 224);
static_assert(offsetof(ThreadSlot, name) == 232 && offsetof(ThreadSlot, lock) == 264 &&
              offsetof(ThreadSlot, throttle_next) == 268 &&
              offsetof(ThreadSlot, lend_from) == 272 && offsetof(ThreadSlot, debug) == 280 &&
              offsetof(ThreadSlot, wait_rb) == 344 && offsetof(ThreadSlot, wait_key2) == 360 &&
              offsetof(ThreadSlot, domain_next) == 376 &&
              offsetof(ThreadSlot, step_cursor) == 400 && offsetof(ThreadSlot, reserved4) == 512);

// ---- §3.3 ------------------------------------------------------------------------------------
inline constexpr uint8_t kUnlimited = 1 << 0, kKernelContext = 1 << 1, kAdmitted = 1 << 2; // cflags

struct alignas(64) SchedContextSlot {
	ObjectHeader header;
	Kind kind;
	uint8_t priority;
	uint8_t hint;
	uint8_t cflags;
	uint32_t weight;
	uint64_t quantum_ns;
	uint64_t budget_ns; // 0: unlimited
	uint64_t period_ns;
	uint64_t budget; // §3.4: epoch << 48 | ns left in this period; atomic
	uint64_t next_refill;
	uint32_t ctx_lock; // a leaf, rank 85
	Idx throttled_head;
	uint32_t throttled_count;
	uint16_t home_core;
	uint16_t reserved0;
	uint64_t refill_expiry;
	RbLink refill_link;
	uint8_t refill_kind; // 0: not in a timer tree
	uint8_t reserved1[3];
	uint32_t bound_threads;
	uint32_t class_mask;
	uint64_t deadline_ns;
	uint64_t misses;
	Idx miss_signal;
	uint32_t admitted_core;
	uint64_t util_ppm;
	Idx throttled_tail;    // the list is a FIFO, under ctx_lock
	uint32_t release_left; // threads the last refill still has to release
	uint8_t reserved2[56];
};
static_assert(sizeof(SchedContextSlot) == 256);
static_assert(offsetof(SchedContextSlot, kind) == 64 && offsetof(SchedContextSlot, weight) == 68 &&
              offsetof(SchedContextSlot, quantum_ns) == 72 &&
              offsetof(SchedContextSlot, budget) == 96 &&
              offsetof(SchedContextSlot, ctx_lock) == 112 &&
              offsetof(SchedContextSlot, home_core) == 124 &&
              offsetof(SchedContextSlot, refill_expiry) == 128 &&
              offsetof(SchedContextSlot, refill_link) == 136 &&
              offsetof(SchedContextSlot, refill_kind) == 148 &&
              offsetof(SchedContextSlot, bound_threads) == 152 &&
              offsetof(SchedContextSlot, deadline_ns) == 160 &&
              offsetof(SchedContextSlot, util_ppm) == 184);

inline ThreadSlot& thread_of(ObjectHeader& o)
{
	return reinterpret_cast<ThreadSlot&>(o);
}
inline SchedContextSlot& context_of(ObjectHeader& o)
{
	return reinterpret_cast<SchedContextSlot&>(o);
}

} // namespace kaos::core::sched
