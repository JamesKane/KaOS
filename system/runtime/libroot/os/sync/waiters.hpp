// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Threads that wait in order (LLD-04.4 §3): each on a word of its own, on its own stack, in a list
// under the object's lock.
#pragma once

#include "benaphore.hpp"

namespace kaos::root::sync {

enum class Answer : uint8_t { ok, gone, would_block, timed_out, interrupted, bad_value, no_memory };

enum Wake : uint32_t { kWaiting, kGranted, kDeleted, kInterrupted };

struct Waiter {
	uint32_t word = kWaiting;
	bool linked = false;
	int32_t needs = 0;       // a semaphore's: still missing
	void* message = nullptr; // a port's: a writer's own, or what a reader got
	bool looks = false;      // a reader that leaves the message there
	uint64_t size = 0;       // and what it saw
	Waiter* next = nullptr;
	Waiter* previous = nullptr;
};

// A thread that is killed is out of its wait by this, before its stack goes (§6).
struct Blocked {
	void (*undo)(Blocked*) = nullptr;
};

struct WaiterList {
	Waiter* first = nullptr;
	Waiter* last = nullptr;

	void append(Waiter& w)
	{
		w.next = nullptr;
		w.previous = last;
		(last != nullptr ? last->next : first) = &w;
		last = &w;
		w.linked = true;
	}
	void unlink(Waiter& w)
	{
		(w.previous != nullptr ? w.previous->next : first) = w.next;
		(w.next != nullptr ? w.next->previous : last) = w.previous;
		w.linked = false;
	}
};

// Those taken off a list, to be told after the lock is free. A waiter is gone as soon as its word
// is written: the wake that follows may find anything there, which no sleeper minds. Whoever has
// chosen must tell, so it is not killed in between.
template <class S> class Chosen
{
  public:
	void add(WaiterList& from, Waiter& w)
	{
		if (first_ == nullptr) {
			S::enter();
		}
		from.unlink(w);
		w.next = nullptr;
		(last_ != nullptr ? last_->next : first_) = &w;
		last_ = &w;
	}
	void tell(Wake what)
	{
		if (first_ == nullptr) {
			return;
		}
		for (Waiter* w = first_; w != nullptr;) {
			Waiter* const next = w->next;
			uint32_t* const word = &w->word;
			S::store32(word, what, Order::release);
			S::wake(word, 1);
			w = next;
		}
		first_ = last_ = nullptr;
		S::leave();
	}

  private:
	Waiter* first_ = nullptr;
	Waiter* last_ = nullptr;
};

// Sleeps until `w` has been told something. When the time is over, `give_up` takes it off the list
// under the lock, and the answer is kWaiting; when `how` made the word kInterrupted, it is that.
// One that was chosen meanwhile is told, and stays: the chooser's word is the last.
template <class S, class How, class GiveUp>
uint32_t sleep(Waiter& w, uint32_t* lock, uint64_t deadline, How& how, GiveUp&& give_up)
{
	how.begin(&w.word);
	for (bool chosen = false;;) {
		const uint32_t word = S::load32(&w.word, Order::acquire);
		if (word != kWaiting && word != kInterrupted) {
			S::blocked(nullptr);
			how.end();
			return word;
		}
		if ((word == kWaiting || chosen) && S::wait(&w.word, word, deadline)) {
			continue;
		}
		bool out = false;
		{
			const Held<S> held(lock);
			if (w.linked) {
				give_up();
				out = true;
				S::blocked(nullptr);
			}
		}
		if (out) {
			how.end();
			return word;
		}
		chosen = true;
		deadline = kNoLimit; // its word is about to be written
	}
}

} // namespace kaos::root::sync
