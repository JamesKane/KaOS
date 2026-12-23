// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The end of a domain (LLD-02.3 §4.12): domain_kill, or its last thread's exit. Its threads are
// killed and its children, then, when all of them have gone, its mappings are removed, its handles
// closed and its frames given back, a bounded step at a time on the reclaim thread. The record
// stays for whoever still names it.
//
// The tree is walked by its links, never by recursion: a domain whose children have yet to end is
// on no queue, and the last child's end puts it on one.
//
// ONE CORE AT A TIME has a reap: `reap_flags`, under the life lock. Whoever finds something for it
// to do kicks it; a kick during a step makes another step follow. A core's queue is that core's
// alone, which pushes to it and whose reclaim thread takes from it, so it has no lock.
//
// A REFERENCE of the reap's own keeps the record from the kill to the reap's end.
#pragma once

#include "core.hpp"
#include "threads.hpp"

namespace kaos::core::sched {

using object::kReapAgain;
using object::kReapQueued;
using object::kReapRunning;

// The host tests' and models' controls.
struct ReapFlaws {
	bool ends_with_children = false; // a domain ends before its children have
	bool kick_lost = false;          // a kick during a step is forgotten
};
template <class W> consteval ReapFlaws reap_flaws_of()
{
	if constexpr (requires { W::reap_flaws; }) {
		return W::reap_flaws;
	} else {
		ReapFlaws f{};
#ifdef KAOS_REAP_FLAW_ENDS_WITH_CHILDREN
		f.ends_with_children = true;
#endif
#ifdef KAOS_REAP_FLAW_KICK_LOST
		f.kick_lost = true;
#endif
		return f;
	}
}

template <class P> class Reap
{
  public:
	using W = typename P::W;
	using Threads = sched::Threads<P>;
	using Order = sync::Order;
	using Status = obj::Status;
	using KillThread = void (*)(ThreadSlot&, int64_t code);

	// The caller pins `d`. Its first end counts, with that one's code.
	static Status kill(DomainSlot& d, int64_t code)
	{
		{
			const Guard g(&d.header.lock, obj::kRankLife);
			if (d.life != Life::live) {
				return Status::ok;
			}
			if (const Status s = Threads::begin_end(d, code); s != Status::ok) {
				return s; // revoked: its last reference has gone, and its teardown does it all
			}
		}
		kick(d);
		return Status::ok;
	}

	// There may be something to do for the reap of `d`, which the caller keeps alive.
	static void kick(DomainSlot& d)
	{
		{
			const Guard g(&d.header.lock, obj::kRankLife);
			if (d.life != Life::dying || (d.reap_flags & kReapQueued) != 0) {
				return;
			}
			if ((d.reap_flags & kReapRunning) != 0) {
				d.reap_flags = kFlaws.kick_lost ? kReapRunning : uint8_t(kReapRunning | kReapAgain);
				return;
			}
			d.reap_flags = kReapQueued;
		}
		push(d);
	}

	static bool pending(uint32_t core) { return P::sched_core(core).reap_head != kNull; }

	// One step of the oldest reap on `core`'s queue. False: there was none.
	static bool run_one(uint32_t core, KillThread kill_thread)
	{
		SchedCore& c = P::sched_core(core);
		if (c.reap_head == kNull) {
			return false;
		}
		DomainSlot& d = Threads::domain_at(c.reap_head);
		c.reap_head = d.reap_next;
		if (c.reap_head == kNull) {
			c.reap_tail = kNull;
		}
		{
			const Guard g(&d.header.lock, obj::kRankLife);
			d.reap_flags = kReapRunning;
		}
		const Did did = step(d, kill_thread);
		if (did == Did::All) {
			P::objects().release_ref(d.header, gen_of(d));
			return true;
		}
		bool again;
		{
			const Guard g(&d.header.lock, obj::kRankLife);
			again = did == Did::Some || (d.reap_flags & kReapAgain) != 0;
			d.reap_flags = again ? kReapQueued : uint8_t(0);
		}
		if (again) {
			push(d);
		}
		return true;
	}

  private:
	using Guard = obj::TicketGuard<W>;
	static constexpr ReapFlaws kFlaws = reap_flaws_of<W>();
	enum class Did : uint8_t { Some, Waits, All };

	static uint64_t gen_of(const DomainSlot& d) // of one the caller keeps alive
	{
		return obj::generation(W::load(&d.header.state, Order::relaxed));
	}
	static void push(DomainSlot& d)
	{
		SchedCore& c = P::sched_core(W::core());
		const uint32_t me = Threads::index_of(d.header);
		d.reap_next = kNull;
		(c.reap_tail != kNull ? Threads::domain_at(c.reap_tail).reap_next : c.reap_head) = me;
		c.reap_tail = me;
	}
	static bool pin(ObjectHeader& o)
	{
		const uint64_t gen = obj::generation(W::load(&o.state, Order::relaxed));
		obj::PinResult r;
		while ((r = P::objects().try_pin(o, gen)) == obj::PinResult::limit) {
		}
		return r == obj::PinResult::pinned;
	}

	static Did step(DomainSlot& d, KillThread kill_thread)
	{
		uint32_t n = 0;
		for (; n < obj::kStepUnits; n++) {
			ThreadSlot* t = nullptr;
			DomainSlot* child = nullptr;
			{ // what is on a list is not dead yet, or its end is about to take it off
				const Guard g(&d.header.lock, obj::kRankLife);
				if (d.reap_thread != kNull) {
					ThreadSlot& x = Threads::thread_at(d.reap_thread);
					d.reap_thread = x.domain_next;
					t = pin(x.header) ? &x : nullptr;
				} else if (d.reap_child != 0) {
					DomainSlot& x = Threads::domain_at(d.reap_child);
					d.reap_child = x.next_sibling;
					child = pin(x.header) ? &x : nullptr;
				} else if (d.live_threads != 0 ||
				           (d.first_child != 0 && !kFlaws.ends_with_children)) {
					return Did::Waits;
				} else {
					break;
				}
			}
			if (t != nullptr) {
				kill_thread(*t, d.exit_code);
				P::objects().unpin(t->header);
			}
			if (child != nullptr) {
				(void)kill(*child, d.exit_code);
				P::objects().unpin(child->header);
			}
		}
		if (n == obj::kStepUnits || !P::unmap_all(d) || !Threads::close_handles(d)) {
			return Did::Some;
		}
		Threads::give_back(d);
		if constexpr (requires { P::reaped(d); }) {
			P::reaped(d); // the first program's end is the system's (LLD-03.2 §4.1)
		}
		if (Threads::K::domain_reaped != nullptr) {
			Threads::K::domain_reaped(d.header);
		} else {
			const Guard g(&d.header.lock, obj::kRankLife);
			object::set_life(d, Life::reaped);
		}
		Threads::unlink_child(d);
		return Did::All;
	}
};

} // namespace kaos::core::sched
