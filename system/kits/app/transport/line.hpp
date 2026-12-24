// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The threads that wait at the sending side of a connection, for space or for an answer (LLD-04.2
// §4.8). One of them, the reader, sleeps on the connection's signal and looks for all; the others
// sleep on a word of their own. The model runs this code.
//
// C is the connection. Under its lock:
//   dead()                   nothing comes any more
//   answers()                reads each answer that is there, and calls served() for who asked
//   fits(waiter)             there is space for him; it remembers how much it saw
//   prepare(space)           says where to ring: at the next answer, and at the next space if
//   asked;
//                            false: something has come
//   prepare_space()          the second alone, for a reader that is asleep already: at more than
//                            fits() saw
//   unprepare()              both
// and lock(), unlock(), sleep(deadline), and wait(word, seen, deadline), wake(word).
// The two that sleep answer false when the time is over.
#pragma once

#include <SupportDefs.h>
#include <kaos/abi/types.h>

namespace BPrivate {

struct LineFlaws {
	bool not_handed_on = false; // a reader that leaves tells nobody
	bool space_untold = false;  // who comes for space leaves the sleeping reader as it is
};

struct Waiter {
	bool for_space = false;
	bool done = false; // it has its answer, or its turn
	uint32 word = 0;   // changes when it is woken
	uint32 id = 0;     // of its question
	uint32 size = 0;   // what it wants room for
	bool asks = false; // and for an answer too
	void* answer = nullptr;
	Waiter* next = nullptr;
};

enum class WaitEnd : uint8 { done, dead, late };

template <class C, LineFlaws F = {}> class Line
{
  public:
	// Under the lock, before and after. Whoever waited for space keeps his turn until he has let
	// go of the lock: he calls look() when his message is in.
	WaitEnd wait(C& c, Waiter& me, uint64 deadline)
	{
		append(me);
		bool late = false;
		for (;;) {
			look(c);
			if (me.done || late || c.dead()) {
				break;
			}
			if (reader_ == nullptr) {
				reader_ = &me;
				if (c.prepare(first_for_space() != nullptr)) {
					c.unlock();
					late = !c.sleep(deadline);
					c.lock();
				}
				c.unprepare();
				reader_ = nullptr;
			} else {
				// The reader may have gone to sleep when nobody waited for space.
				if (!F.space_untold && first_for_space() == &me && !c.prepare_space()) {
					continue;
				}
				const uint32 seen = me.word;
				c.unlock();
				late = !c.wait(me.word, seen, deadline);
				c.lock();
			}
		}
		remove(me);
		if (!me.done) {
			look(c); // the next may have his turn now
		}
		if (reader_ == nullptr && !F.not_handed_on) {
			hand_on(c);
		}
		return me.done ? WaitEnd::done : c.dead() ? WaitEnd::dead : WaitEnd::late;
	}

	// Serves whom it can.
	void look(C& c)
	{
		c.answers();
		if (Waiter* const first = first_for_space();
		    first != nullptr && !first->done && c.fits(*first)) {
			serve(c, *first);
		}
	}
	void serve(C& c, Waiter& w)
	{
		w.done = true;
		wake(c, w);
	}
	Waiter* asker(uint32 id) const
	{
		Waiter* w = first_;
		while (w != nullptr && (w->for_space || w->done || w->id != id)) {
			w = w->next;
		}
		return w;
	}
	bool wanted() const { return first_for_space() != nullptr; } // somebody waits for space
	bool empty() const { return first_ == nullptr; }

  private:
	void wake(C& c, Waiter& w)
	{
		if (&w != reader_) {
			w.word++;
			c.wake(w.word);
		}
	}
	// Somebody must look from now on.
	void hand_on(C& c)
	{
		for (Waiter* w = first_; w != nullptr; w = w->next) {
			if (!w->done) {
				wake(c, *w);
				return;
			}
		}
	}
	Waiter* first_for_space() const
	{
		Waiter* w = first_;
		while (w != nullptr && !w->for_space) {
			w = w->next;
		}
		return w;
	}
	void append(Waiter& w)
	{
		Waiter** at = &first_;
		while (*at != nullptr) {
			at = &(*at)->next;
		}
		*at = &w;
	}
	void remove(Waiter& w)
	{
		for (Waiter** at = &first_; *at != nullptr; at = &(*at)->next) {
			if (*at == &w) {
				*at = w.next;
				break;
			}
		}
	}

	Waiter* first_ = nullptr;
	Waiter* reader_ = nullptr;
};

} // namespace BPrivate
