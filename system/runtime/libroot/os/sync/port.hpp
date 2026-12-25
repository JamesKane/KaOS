// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BeOS's port within a team (LLD-04.4 §4.5): messages in order, a limit to their number, readers
// and writers each in the order in which they came. A message goes from hand to hand: a writer
// that waits has made its message already, and the read that makes room puts it into the queue; a
// reader that waits is given the message itself.
#pragma once

#include "waiters.hpp"

namespace kaos::root::sync {

struct PortMessage {
	PortMessage* next = nullptr;
	int64_t sender = 0;
	uint64_t size = 0; // of the bytes, which follow
	int32_t code = 0;

	void* bytes() { return this + 1; }
};

template <class S> class Port
{
  public:
	void init(uint32_t capacity) { capacity_ = capacity; }

	// The message is the port's if the answer is ok, else still the caller's.
	Answer write(PortMessage* m, uint64_t deadline)
	{
		Uninterrupted how;
		return write(m, deadline, how);
	}
	template <class How> Answer write(PortMessage* m, uint64_t deadline, How& how)
	{
		Wait wait;
		Chosen<S> chosen;
		{
			const Held<S> held(&lock_);
			if (closed_) {
				return Answer::gone;
			}
			if (count_ < capacity_ && writers_.first == nullptr) {
				arrive(m, chosen);
			} else if (deadline == kPoll) {
				return Answer::would_block;
			} else {
				wait.waiter.message = m;
				join(wait, writers_);
			}
		}
		chosen.tell(kGranted);
		return wait.on == nullptr ? Answer::ok : finish(wait, deadline, how);
	}

	// The first message, which is the caller's then.
	Answer read(PortMessage*& out, uint64_t deadline)
	{
		Uninterrupted how;
		return read(out, deadline, how);
	}
	template <class How> Answer read(PortMessage*& out, uint64_t deadline, How& how)
	{
		Wait wait;
		Chosen<S> chosen;
		{
			const Held<S> held(&lock_);
			if (first_ != nullptr) {
				out = depart(chosen);
			} else if (closed_) {
				return Answer::gone;
			} else if (deadline == kPoll) {
				return Answer::would_block;
			} else {
				join(wait, readers_);
			}
		}
		chosen.tell(kGranted);
		if (wait.on == nullptr) {
			return Answer::ok;
		}
		const Answer a = finish(wait, deadline, how);
		out = static_cast<PortMessage*>(wait.waiter.message);
		return a;
	}

	// The first message's size. It stays.
	Answer look(uint64_t& size, uint64_t deadline)
	{
		Wait wait;
		{
			const Held<S> held(&lock_);
			if (first_ != nullptr) {
				size = first_->size;
				return Answer::ok;
			}
			if (closed_) {
				return Answer::gone;
			}
			if (deadline == kPoll) {
				return Answer::would_block;
			}
			wait.waiter.looks = true;
			join(wait, readers_);
		}
		Uninterrupted how;
		const Answer a = finish(wait, deadline, how);
		size = wait.waiter.size;
		return a;
	}

	// Nothing comes in any more. What is there can be read.
	void close()
	{
		Chosen<S> chosen;
		{
			const Held<S> held(&lock_);
			closed_ = true;
			empty(writers_, chosen);
			empty(readers_, chosen); // one waits only where nothing is
		}
		chosen.tell(kDeleted);
	}

	// After close(): what is left, for the caller to free.
	PortMessage* drain()
	{
		const Held<S> held(&lock_);
		PortMessage* const all = first_;
		first_ = last_ = nullptr;
		count_ = 0;
		return all;
	}

	struct Numbers {
		uint32_t capacity, count, total;
		bool closed;
	};
	Numbers numbers()
	{
		const Held<S> held(&lock_);
		return {capacity_, count_, total_, closed_};
	}

  private:
	struct Wait : Blocked {
		Port* on = nullptr;
		WaiterList* in = nullptr;
		Waiter waiter;
	};

	void join(Wait& w, WaiterList& list)
	{
		w.on = this;
		w.in = &list;
		w.undo = [](Blocked* b) {
			auto* const w = static_cast<Wait*>(b);
			w->on->abandon(*w);
		};
		list.append(w.waiter);
		S::blocked(&w);
	}
	template <class How> Answer finish(Wait& w, uint64_t deadline, How& how)
	{
		switch (sleep<S>(w.waiter, &lock_, deadline, how, [&] { w.in->unlink(w.waiter); })) {
		case kGranted:
			return Answer::ok;
		case kDeleted:
			return Answer::gone;
		case kInterrupted:
			return Answer::interrupted;
		default:
			return Answer::timed_out;
		}
	}
	// A message that has its place: to the first reader, past those that only look.
	void arrive(PortMessage* m, Chosen<S>& chosen)
	{
		while (readers_.first != nullptr) {
			Waiter& w = *readers_.first;
			chosen.add(readers_, w);
			if (!w.looks) {
				w.message = m;
				total_++;
				return;
			}
			w.size = m->size;
		}
		m->next = nullptr;
		(last_ != nullptr ? last_->next : first_) = m;
		last_ = m;
		count_++;
	}
	PortMessage* depart(Chosen<S>& chosen)
	{
		PortMessage* const m = first_;
		first_ = m->next;
		last_ = first_ == nullptr ? nullptr : last_;
		count_--;
		total_++;
		if (writers_.first != nullptr && !S::kFlaws.room_untold) {
			Waiter& w = *writers_.first;
			chosen.add(writers_, w);
			arrive(static_cast<PortMessage*>(w.message), chosen);
		}
		return m;
	}
	static void empty(WaiterList& list, Chosen<S>& chosen)
	{
		while (list.first != nullptr) {
			chosen.add(list, *list.first);
		}
	}
	// A killed reader's message is the first again. A killed writer's own is lost with it.
	void abandon(Wait& w)
	{
		if (S::kFlaws.not_undone) {
			return;
		}
		Chosen<S> chosen;
		{
			const Held<S> held(&lock_);
			if (w.waiter.linked) {
				w.in->unlink(w.waiter);
			} else if (w.in == &readers_ && w.waiter.message != nullptr) {
				auto* const m = static_cast<PortMessage*>(w.waiter.message);
				m->next = first_;
				first_ = m;
				last_ = last_ == nullptr ? m : last_;
				count_++;
				while (readers_.first != nullptr && first_ != nullptr) {
					Waiter& next = *readers_.first;
					chosen.add(readers_, next);
					if (next.looks) {
						next.size = first_->size;
					} else {
						next.message = depart(chosen);
					}
				}
			}
		}
		chosen.tell(kGranted);
	}

	alignas(8) uint32_t lock_ = 0;
	uint32_t capacity_ = 0;
	uint32_t count_ = 0;
	uint32_t total_ = 0; // read so far
	PortMessage* first_ = nullptr;
	PortMessage* last_ = nullptr;
	WaiterList readers_, writers_;
	bool closed_ = false;
};

} // namespace kaos::root::sync
