// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The sync objects on Athanor (LLD-04.4): addr_wait, and what each thread notes about itself so
// that one that is killed can be got out of what it was in.
#pragma once

#include "waiters.hpp"

#include <kaos/abi/calls.h>
#include <kaos/abi/status.h>
#include <kaos/abi/syscall.h>

namespace kaos::root {

class Interrupt;

struct ThreadNote {    // all 0 at first, as the thread's record is
	uint32_t critical; // how many inner locks it holds, with the bits below
	uint32_t use;      // the kind of object it is in, and its number
	int32_t used;
	sync::Blocked* blocked; // and how to end its wait there
	Interrupt* interrupt;   // or a signal may end it (signal/interrupt.hpp)
	uint32_t* joins;        // the state of the thread that it waits for
	int64_t koid;
};
inline constexpr uint32_t kDying = 1u << 31;  // it is being killed: it enters nothing any more
inline constexpr uint32_t kToldTo = 1u << 30; // it ends itself when it is out of its lock

// thread/thread.cpp: the caller's own, and the end of one that was told to.
ThreadNote& this_note();
[[noreturn]] void end_killed_thread();
// Gets a thread that has been killed out of what it was in. After its end, before its stack goes.
void undo_waits(ThreadNote& note);

kaos_handle_t own_domain();
uint64_t monotonic_ns();
uint64_t realtime_ns();

namespace sync {

#ifndef KAOS_ROOT_SYNC_FLAWS
#define KAOS_ROOT_SYNC_FLAWS
#endif

struct Sys {
	static constexpr Flaws kFlaws{KAOS_ROOT_SYNC_FLAWS};

	static constexpr int order(Order o)
	{
		switch (o) {
		case Order::relaxed:
			return __ATOMIC_RELAXED;
		case Order::acquire:
			return __ATOMIC_ACQUIRE;
		case Order::release:
			return __ATOMIC_RELEASE;
		case Order::acq_rel:
			return __ATOMIC_ACQ_REL;
		default:
			return __ATOMIC_SEQ_CST;
		}
	}
	static uint32_t load32(const uint32_t* p, Order o)
	{
		return o == Order::relaxed ? __atomic_load_n(p, __ATOMIC_RELAXED)
		                           : __atomic_load_n(p, __ATOMIC_ACQUIRE);
	}
	static void store32(uint32_t* p, uint32_t v, Order o)
	{
		o == Order::relaxed ? __atomic_store_n(p, v, __ATOMIC_RELAXED)
		                    : __atomic_store_n(p, v, __ATOMIC_RELEASE);
	}
	static uint32_t fetch_add32(uint32_t* p, uint32_t v, Order o)
	{
		return __atomic_fetch_add(p, v, order(o));
	}
	static uint32_t exchange32(uint32_t* p, uint32_t v, Order o)
	{
		return __atomic_exchange_n(p, v, order(o));
	}
	static bool cas32(uint32_t* p, uint32_t expect, uint32_t want, Order o)
	{
		return __atomic_compare_exchange_n(p, &expect, want, false, order(o), __ATOMIC_RELAXED);
	}
	static uint64_t load(const void* p, Order o)
	{
		const auto* const w = static_cast<const uint64_t*>(p);
		return o == Order::relaxed ? __atomic_load_n(w, __ATOMIC_RELAXED)
		                           : __atomic_load_n(w, __ATOMIC_ACQUIRE);
	}
	static void store(void* p, uint64_t v, Order o)
	{
		auto* const w = static_cast<uint64_t*>(p);
		o == Order::relaxed ? __atomic_store_n(w, v, __ATOMIC_RELAXED)
		                    : __atomic_store_n(w, v, __ATOMIC_RELEASE);
	}
	static uint64_t fetch_add(void* p, uint64_t v, Order o)
	{
		return __atomic_fetch_add(static_cast<uint64_t*>(p), v, order(o));
	}
	static bool cas(void* p, uint64_t expect, uint64_t want, Order o)
	{
		return __atomic_compare_exchange_n(static_cast<uint64_t*>(p), &expect, want, false,
		                                   order(o), __ATOMIC_RELAXED);
	}
	static void fence(Order) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }

	static bool wait(const uint32_t* word, uint32_t expected, uint64_t deadline)
	{
		return kaos_syscall(KAOS_SYS_ADDR_WAIT, reinterpret_cast<uint64_t>(word), expected,
		                    deadline, 0, 0, 0)
		           .status != KAOS_TIMED_OUT;
	}
	static void wake(const uint32_t* word, uint32_t count)
	{
		(void)kaos_syscall(KAOS_SYS_ADDR_WAKE, reinterpret_cast<uint64_t>(word), count, 0, 0, 0, 0);
	}

	static void enter()
	{
		ThreadNote& n = this_note();
		if ((__atomic_fetch_add(&n.critical, 1, __ATOMIC_ACQUIRE) & kDying) != 0) {
			for (const uint32_t never = 0;;) {
				(void)wait(&never, 0, kNoLimit); // the kernel ends it here
			}
		}
	}
	static void leave()
	{
		if (__atomic_fetch_sub(&this_note().critical, 1, __ATOMIC_RELEASE) == (kToldTo | 1)) {
			end_killed_thread();
		}
	}
	static void blocked(Blocked* b) { __atomic_store_n(&this_note().blocked, b, __ATOMIC_RELEASE); }
};

} // namespace sync
} // namespace kaos::root
