// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BeOS's semaphore within a team (LLD-04.4 §4.3): first come, first served, several units at once.
// The count is what is free minus all that the waiters still need, so below 0 threads wait, and
// from 0 on nobody does. Below 0 it changes under the lock alone.
#pragma once

#include "waiters.hpp"

namespace kaos::root::sync {

template <class S> class Semaphore
{
  public:
	void init(int32_t count) { S::store32(&count_, uint32_t(count), Order::relaxed); }

	// Who waits, first to last: under the lock, or for a model.
	const WaiterList& line() const { return waiters_; }
	int32_t count() const { return int32_t(S::load32(&count_, Order::relaxed)); }

	Answer acquire(int32_t n, uint64_t deadline)
	{
		Uninterrupted how;
		return acquire(n, deadline, how);
	}
	template <class How> Answer acquire(int32_t n, uint64_t deadline, How& how)
	{
		if (n < 1) {
			return Answer::bad_value;
		}
		if (take(n)) {
			return Answer::ok;
		}
		Wait wait;
		{
			const Held<S> held(&lock_);
			if (deleted_) {
				return Answer::gone;
			}
			int32_t c = 0;
			do {
				if (take(n)) {
					return Answer::ok;
				}
				if (deadline == kPoll) {
					return Answer::would_block;
				}
				c = count();
				if (c < INT32_MIN + n) {
					return Answer::bad_value;
				}
			} while (c >= n || !change(c, c - n, Order::acquire));
			wait.on = this;
			wait.wants = n;
			wait.waiter.needs = c > 0 ? n - c : n;
			waiters_.append(wait.waiter);
			wait.undo = [](Blocked* b) {
				auto* const w = static_cast<Wait*>(b);
				w->on->abandon(*w);
			};
			S::blocked(&wait);
		}
		Chosen<S> chosen;
		const uint32_t told =
		    sleep<S>(wait.waiter, &lock_, deadline, how, [&] { leave_line(wait, chosen); });
		chosen.tell(kGranted);
		return told == kGranted       ? Answer::ok
		       : told == kDeleted     ? Answer::gone
		       : told == kInterrupted ? Answer::interrupted
		                              : Answer::timed_out;
	}

	// `all`: what those that wait need, and no more. `if_waiting`: that at most.
	Answer release(int32_t n, bool all = false, bool if_waiting = false)
	{
		if (n < 0 || (n == 0 && !all && !if_waiting)) {
			return Answer::bad_value;
		}
		int32_t c = count();
		while (c >= 0 && !all && !(if_waiting && !S::kFlaws.always_releases)) {
			if (c > INT32_MAX - n) {
				return Answer::bad_value;
			}
			if (change(c, c + n, Order::release)) {
				return Answer::ok;
			}
			c = count();
		}
		Chosen<S> chosen;
		{
			const Held<S> held(&lock_);
			if (deleted_) {
				return Answer::gone;
			}
			for (;;) {
				c = count();
				const int32_t wanted = c < 0 && c != INT32_MIN ? -c : c < 0 ? INT32_MAX : 0;
				const int32_t given = all ? wanted : if_waiting && wanted < n ? wanted : n;
				if (c > INT32_MAX - given) {
					return Answer::bad_value;
				}
				if (c >= 0) { // the short ways change it too
					if (!change(c, c + given, Order::release)) {
						continue;
					}
				} else {
					give(given, chosen);
				}
				break;
			}
		}
		chosen.tell(kGranted);
		return Answer::ok;
	}

	void close()
	{
		Chosen<S> chosen;
		{
			const Held<S> held(&lock_);
			deleted_ = true;
			while (waiters_.first != nullptr) {
				chosen.add(waiters_, *waiters_.first);
			}
		}
		chosen.tell(kDeleted);
	}

  private:
	struct Wait : Blocked {
		Semaphore* on = nullptr;
		int32_t wants = 0;
		Waiter waiter;
	};

	bool change(int32_t from, int32_t to, Order o)
	{
		return S::cas32(&count_, uint32_t(from), uint32_t(to), o);
	}
	// The short way.
	bool take(int32_t n)
	{
		for (int32_t c = count(); c >= n || (S::kFlaws.jumps_queue && waiters_.first != nullptr);
		     c = count()) {
			if (change(c, c - n, Order::acquire)) {
				return true;
			}
		}
		return false;
	}
	// Under the lock, the count below 0 or just raised to what is free.
	void give(int32_t n, Chosen<S>& chosen)
	{
		S::fetch_add32(&count_, uint32_t(n), Order::release);
		while (n > 0 && waiters_.first != nullptr) {
			Waiter& w = *waiters_.first;
			const int32_t part = n < w.needs ? n : w.needs;
			w.needs -= part;
			n -= part;
			if (w.needs == 0) {
				chosen.add(waiters_, w);
			}
		}
	}
	void leave_line(Wait& w, Chosen<S>& chosen)
	{
		waiters_.unlink(w.waiter);
		const int32_t got = w.wants - w.waiter.needs;
		S::fetch_add32(&count_, uint32_t(w.waiter.needs), Order::release);
		if (!S::kFlaws.part_lost) {
			give(got, chosen);
		}
	}
	void abandon(Wait& w)
	{
		if (S::kFlaws.not_undone) {
			return;
		}
		Chosen<S> chosen;
		{
			const Held<S> held(&lock_);
			if (w.waiter.linked) {
				leave_line(w, chosen);
			}
		}
		chosen.tell(kGranted);
	}

	alignas(8) uint32_t count_ = 0;
	alignas(8) uint32_t lock_ = 0;
	WaiterList waiters_;
	bool deleted_ = false;
};

} // namespace kaos::root::sync
