// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The benaphore (LLD-04.4 §4.1), and what the sync objects ask of the system below them. S is that
// system: libroot's is the kernel's addr_wait, the tests have the host's futex and the checker's.
//
//   load32, store32, fetch_add32, exchange32, cas32, load, store, fetch_add, cas, fence
//   wait(word, expected, deadline)   true: woken, or the word is another. false: the time is over
//   wake(word, count)
//   enter(), leave()                 around each hold of an inner lock: no kill in between (§6)
//   blocked(Blocked*)                what to undo if this thread is killed while it waits
//   kFlaws                           the controls
//
// A deadline is the kernel's: 0 for ever, 1 not at all, else nanoseconds on its clock.
#pragma once

#include <kaos/sync/order.hpp>
#include <stdint.h>

namespace kaos::root::sync {

using kaos::sync::Order;

inline constexpr uint64_t kNoLimit = 0, kPoll = 1;

struct Flaws {
	bool wake_forgotten = false; // unlock stores 0, and wakes only if the word was 1
	bool stays_slow = false;     // a lock is always taken with 2
	bool part_lost = false;      // what a waiter had got is not given back at its timeout
	bool jumps_queue = false;    // the short way takes a unit past one that waits
	bool no_fence = false;       // sem_t without its fences
	bool always_releases = false;
	bool room_untold = false; // a read does not bring the next writer's message
	bool not_undone = false;  // a killed thread stays in the list
	bool freed_twice = false; // each that finds a dying object empty frees it
	bool looks_late = false;  // waitpid() reads the event's count after it has looked
	bool asks_early = false;  // kill() asks first whether the child listens (spawn/outside.hpp)
};

template <class S> class Benaphore
{
  public:
	static bool try_lock(uint32_t* b) { return S::cas32(b, 0, 1, Order::acquire); }

	// False: the time is over.
	static bool lock(uint32_t* b, uint64_t deadline = kNoLimit)
	{
		if (!S::kFlaws.stays_slow && try_lock(b)) {
			return true;
		}
		if (deadline == kPoll) {
			return false;
		}
		while (S::exchange32(b, 2, Order::acquire) != 0) {
			if (!S::wait(b, 2, deadline)) {
				return false; // the word stays at 2: the next unlock wakes once too often
			}
		}
		return true;
	}

	static void unlock(uint32_t* b)
	{
		if (S::exchange32(b, 0, Order::release) == (S::kFlaws.wake_forgotten ? 1 : 2)) {
			S::wake(b, 1);
		}
	}
};

// An inner lock, held for a few instructions.
template <class S> class Held
{
  public:
	explicit Held(uint32_t* lock) : lock_(lock)
	{
		S::enter();
		if constexpr (requires {
			              S::hold(lock_);
		              }) { // the checker's: the benaphore has its own model
			S::hold(lock_);
		} else {
			Benaphore<S>::lock(lock_);
		}
	}
	~Held()
	{
		if constexpr (requires { S::let_go(lock_); }) {
			S::let_go(lock_);
		} else {
			Benaphore<S>::unlock(lock_);
		}
		S::leave();
	}
	Held(const Held&) = delete;
	Held& operator=(const Held&) = delete;

  private:
	uint32_t* lock_;
};

// A wait that nothing ends but its object and the time. Its counterpart is signal/interrupt.hpp's:
// `begin` with the word that is slept on, `end`, and for a count that teams share `over` before
// each sleep.
struct Uninterrupted {
	void begin(uint32_t*) {}
	bool over() { return false; }
	void end() {}
};

// sem_t, and the semaphore that teams share (§4.4): a count, and how many may be asleep.
template <class S> struct SharedCount {
	// False: the time is over, or `how` is.
	static bool wait(uint32_t* count, uint32_t* waiters, uint64_t deadline)
	{
		Uninterrupted how;
		return wait(count, waiters, deadline, how);
	}
	template <class How>
	static bool wait(uint32_t* count, uint32_t* waiters, uint64_t deadline, How& how)
	{
		for (;;) {
			uint32_t c = S::load32(count, Order::relaxed);
			while (c != 0) {
				if (S::cas32(count, c, c - 1, Order::acquire)) {
					return true;
				}
				c = S::load32(count, Order::relaxed);
			}
			if (deadline == kPoll || how.over()) {
				return false;
			}
			S::fetch_add32(waiters, 1, Order::relaxed);
			if constexpr (!S::kFlaws.no_fence) {
				S::fence(Order::seq_cst);
			}
			const bool woken = S::wait(count, 0, deadline);
			S::fetch_add32(waiters, UINT32_MAX, Order::relaxed);
			if (!woken) {
				return false;
			}
		}
	}
	// False: the count is at its end.
	static bool post(uint32_t* count, uint32_t* waiters)
	{
		for (;;) {
			const uint32_t c = S::load32(count, Order::relaxed);
			if (c >= INT32_MAX) {
				return false;
			}
			if (S::cas32(count, c, c + 1, Order::release)) {
				break;
			}
		}
		if constexpr (!S::kFlaws.no_fence) {
			S::fence(Order::seq_cst);
		}
		if (S::load32(waiters, Order::relaxed) != 0) {
			S::wake(count, 1);
		}
		return true;
	}
};

} // namespace kaos::root::sync
