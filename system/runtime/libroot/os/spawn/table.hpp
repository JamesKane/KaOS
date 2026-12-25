// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The records that a parent keeps of its children, and waiting for them (LLD-10.3 §3.3, §4.4).
// Nothing here knows the kernel or libroot: the model checker runs it as it is (`spawn.wait`,
// `sig.child-vs-wait`). `S` is the world of os/sync.
#pragma once

#include "../sync/benaphore.hpp"

#include <stdint.h>

namespace kaos::root {

struct TeamPage;

enum class ChildState : uint8_t { Running, Stopped, Ended };

struct Child {
	int64_t pid = 0; // the domain's koid
	int64_t group = 0, session = 0;
	uint64_t domain = 0, control = 0; // handles; 0 when it has ended
	const TeamPage* page = nullptr;
	int64_t code = 0;                                         // when it has ended: its domain's
	uint64_t cpu_ns = 0, children_cpu_ns = 0, peak_pages = 0; // and what its page said
	ChildState state = ChildState::Running;
	bool changed = false; // and nobody has been told
	bool watched = false;
	uint8_t stop_signal = 0;
	Child* next = nullptr;
};

struct WaitFor {
	int64_t pid = -1;     // one child; 0: of my group; -1: any; -g: of group g
	int64_t my_group = 0; //
	bool stopped = false, continued = false;
};

enum class Look : uint8_t { NoChild, NothingNew, Found };

template <class S> class ChildTable
{
  public:
	using Held = sync::Held<S>;
	uint32_t* lock() { return &lock_; }

	// The others under the lock.
	void add(Child& c)
	{
		c.next = first_;
		first_ = &c;
	}
	Child* first() { return first_; }
	Child* find(int64_t pid)
	{
		Child* c = first_;
		while (c != nullptr && c->pid != pid) {
			c = c->next;
		}
		return c;
	}
	void unlink(Child& c)
	{
		Child** at = &first_;
		while (*at != &c) {
			at = &(*at)->next;
		}
		*at = c.next;
		c.next = nullptr;
	}
	// `news`: what is to be reported. Of one that has ended `ended` is its record, which is off
	// the list now, and the caller's.
	Look look(const WaitFor& w, Child& news, Child*& ended)
	{
		ended = nullptr;
		bool any = false;
		for (Child* c = first_; c != nullptr; c = c->next) {
			if (w.pid > 0     ? c->pid != w.pid
			    : w.pid == 0  ? c->group != w.my_group
			    : w.pid != -1 ? c->group != -w.pid
			                  : false) {
				continue;
			}
			any = true;
			if (!c->changed || (c->state == ChildState::Stopped && !w.stopped) ||
			    (c->state == ChildState::Running && !w.continued)) {
				continue;
			}
			c->changed = false;
			news = *c;
			if (c->state == ChildState::Ended) {
				unlink(*c);
				ended = c;
			}
			return Look::Found;
		}
		return any ? Look::NothingNew : Look::NoChild;
	}

  private:
	alignas(8) uint32_t lock_ = 0;
	Child* first_ = nullptr;
};

enum class Waited : uint8_t { Child, NoChild, NothingNew, Interrupted };

// `Events`: now(), a value that anything that happens changes; over(), a handler ends the wait;
// wait(seen), until it is not `seen` any more.
template <class S, class Events>
Waited wait_child(ChildTable<S>& table, const WaitFor& w, bool no_wait, Events& events, Child& news,
                  Child*& ended)
{
	for (;;) {
		auto seen = events.now(); // before the look: what comes between ends the wait at once
		Look l{};
		{
			const typename ChildTable<S>::Held held(table.lock());
			l = table.look(w, news, ended);
		}
		if constexpr (S::kFlaws.looks_late) {
			seen = events.now();
		}
		if (l != Look::NothingNew) {
			return l == Look::Found ? Waited::Child : Waited::NoChild;
		}
		if (no_wait) {
			return Waited::NothingNew;
		}
		if (events.over()) {
			return Waited::Interrupted;
		}
		events.wait(seen);
	}
}

} // namespace kaos::root
