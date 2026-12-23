// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The stop of a whole domain (LLD-02.7 §4.11): a count on the domain, and a walk over its threads
// that makes each of them look at it. A thread is held by its own stops or its domain's
// (Scheduler::reconcile), and one that is made while the domain is held is born stopped
// (Threads::join_domain).
//
// THE HOLDER. The count goes up in the same step, under the life lock, that notes whose it is. So
// whoever ends the holder finds the hold, though its call was killed in the middle of the walk
// (spike S9).
//
// THE WALK is by koid, in bounded steps, after the count has changed. A thread that joins behind it
// has read the count by itself. Two walks may overlap: each thread is set right by what the counts
// are then.
#pragma once

#include "debug.hpp"

#include <utility>

namespace kaos::core::debug {

template <class P> class DomainStops
{
  public:
	using W = typename P::W;
	using Debug = debug::Debug<P>;
	using Sched = typename Debug::Sched;
	using DomainSlot = object::DomainSlot;
	using Status = obj::Status;

	// Where a call that takes several steps has come to.
	struct Job {
		bool counted;
		typename Debug::Walk walk;
		uint64_t next; // the koid from which on they are to be looked at
	};

	// A step of a stop; `over`: it was the last. `record()` notes the holder, and is under the life
	// lock: only memory, and no other lock but a leaf's. Refused, nothing has been counted.
	template <class Record>
	static Status stop_step(DomainSlot& d, Job& j, bool& over, Record&& record)
	{
		over = false;
		if (!j.counted) {
			const Life g(&d.header.lock, obj::kRankLife);
			if (d.life != object::Life::live) {
				return Status::revoked;
			}
			const uint32_t n = W::load32(&d.stop_count, sync::Order::relaxed);
			if (n == sched::kStopMax) {
				return Status::limit;
			}
			W::store32(&d.stop_count, n + 1, sync::Order::release);
			if (!kFlaws.record_late) {
				record();
			}
			j = {.counted = true, .walk = {}, .next = 0};
			return Status::ok;
		}
		over = walk(d, j);
		if (over && kFlaws.record_late) {
			record();
		}
		return Status::ok;
	}
	// A step of its end, once the record of it is gone.
	static bool resume_step(DomainSlot& d, Job& j)
	{
		if (!j.counted) {
			const Life g(&d.header.lock, obj::kRankLife);
			const uint32_t n = W::load32(&d.stop_count, sync::Order::relaxed);
			KAOS_WORLD_ASSERT(W, n != 0);
			W::store32(&d.stop_count, n - 1, sync::Order::release);
			j = {.counted = true, .walk = {}, .next = 0};
			return false;
		}
		return walk(d, j);
	}

  private:
	using Life = obj::TicketGuard<W>;
	static constexpr DebugFlaws kFlaws = debug_flaws_of<W>();

	static bool walk(DomainSlot& d, Job& j)
	{
		for (uint32_t n = 0; n < obj::kStepUnits; n++) {
			typename Debug::Pinned t;
			if (!Debug::next(d, j.next, j.walk, t)) {
				return false;
			}
			if (j.next == 0) {
				return true;
			}
			j.next++;
			if (t.obj != nullptr) { // else it is at its end
				Sched::reconcile(sched::thread_of(*t.obj));
			}
		}
		return false;
	}
};

} // namespace kaos::core::debug
