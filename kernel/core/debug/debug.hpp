// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a debugger sees and changes of a thread (LLD-02.7 §4.1, §4.4): a domain's threads by koid,
// and a thread's registers while it sleeps. Stops are the scheduler's (Scheduler::stop), and a
// domain's memory is vm.hpp's (Vm::words).
//
// K.59: a thread on a wait queue is there for as long as the queue's lock is held, so its frame is
// whole and nobody else writes it. The record says which queue, without a lock; under the lock it
// must say so still. No pin: the slots are of one kind for ever, and so are their locks.
#pragma once

#include "../sched/scheduler.hpp"

#include <kaos/abi/calls.h>
#include <kaos/abi/status.h>
#include <kaos/abi/structs.h>
#include <span>

namespace kaos::core::debug {

namespace obj = kaos::object;
using sched::State;
using sched::ThreadSlot;
using sched::WaitKind;

inline constexpr uint32_t kThreadsScan = 256; // threads looked at in a step
static_assert(sizeof(kaos_regs) == 32 * sizeof(uint64_t));

// Where a thread was found.
enum class Where : uint8_t {
	Created,     // not started: its frame is its entry's
	Parked,      // stopped
	Restartable, // in a wait whose call can be made again
	Fault,       // waiting for the answer to its fault
	Committed,   // in a call that will be answered
	Moving,      // ready to run, or on its way from one queue to another
	Running,
	Exited,
};

// The host tests' and models' controls.
struct DebugFlaws {
	bool frame_unlocked = false; // the frame is copied when the lock is gone again
	bool ref_trusted = false;    // the record is not looked at again under the lock
	bool rewound_unseen = false; // a thread in a call that can be made again is shown after it
	bool record_late = false;    // a domain's stop is its holder's only when the walk is over
};
template <class W> consteval DebugFlaws debug_flaws_of()
{
	if constexpr (requires { W::debug_flaws; }) {
		return W::debug_flaws;
	} else {
		DebugFlaws f{};
#ifdef KAOS_DEBUG_FLAW_REWOUND_UNSEEN
		f.rewound_unseen = true;
#endif
		return f;
	}
}

template <class P> class Debug
{
  public:
	using W = typename P::W;
	using Order = sync::Order;
	using Threads = sched::Threads<P>;
	using Sched = sched::Scheduler<P>;
	using DomainSlot = object::DomainSlot;
	using Kernel = std::remove_cvref_t<decltype(P::objects())>;
	using Pinned = typename Kernel::Pinned;

	// ---- A domain's threads (§4.1) -----------------------------------------------------------

	// Where a walk that takes several steps has come to. That thread may have left the list by the
	// next step: then the walk begins again.
	struct Walk {
		uint32_t thread;
		uint64_t koid; // 0: at the head
	};

	// The koids above `cursor` of up to `max` threads, in order, and the cursor for more, 0: these
	// are the last. False: the step has ended before the first of them.
	static bool threads(DomainSlot& d, uint64_t cursor, Walk& walk, uint64_t* out, uint32_t max,
	                    uint32_t& n, uint64_t& next)
	{
		const Life g(&d.header.lock, obj::kRankLife);
		n = 0;
		next = 0;
		uint32_t i = begin(d, walk);
		for (uint32_t scanned = 0; i != 0; scanned++) {
			ThreadSlot& t = Threads::thread_at(i);
			if (n == max) {
				next = out[n - 1];
				return true;
			}
			if (scanned >= kThreadsScan && n == 0) { // from the first on, each is one of them
				walk = {i, Threads::koid_of(t)};
				return false;
			}
			if (Threads::koid_of(t) > cursor) {
				out[n++] = Threads::koid_of(t);
			}
			i = t.domain_next;
		}
		return true;
	}
	// The thread with that koid, pinned; none: nothing is. False: the step has ended before it.
	static bool find(DomainSlot& d, uint64_t koid, Walk& walk, Pinned& out)
	{
		uint64_t found = koid;
		return next(d, found, walk, out, true);
	}
	// The first from `koid` on, which becomes its own, 0: there is none. One that has ended, or has
	// yet to be born, is not pinned. `only`: that koid or none.
	static bool next(DomainSlot& d, uint64_t& koid, Walk& walk, Pinned& out, bool only = false)
	{
		const Life g(&d.header.lock, obj::kRankLife);
		uint32_t i = begin(d, walk);
		for (uint32_t scanned = 0; i != 0; scanned++) {
			ThreadSlot& t = Threads::thread_at(i);
			const uint64_t its = Threads::koid_of(t);
			if (its >= koid) {
				if (!only || its == koid) {
					pin(t, out);
				}
				koid = its;
				walk = {i, its};
				return true;
			}
			if (scanned >= kThreadsScan) {
				walk = {i, its};
				return false;
			}
			i = t.domain_next;
		}
		koid = 0;
		return true;
	}

	// ---- Registers (§4.4). The caller pins the thread. ---------------------------------------

	struct Seen {
		uint32_t wait_kind = uint32_t(WaitKind::None);
		uint64_t serial = 0;
		uint64_t flags = 0;
		uint64_t cause = 0;
	};

	static Seen look(ThreadSlot& t)
	{
		Seen seen;
		(void)with_frame(t, [&](Where /*w*/) { seen = see(t); });
		return seen;
	}
	static uint32_t regs_get(ThreadSlot& t, kaos_regs& r, Seen& seen)
	{
		const Where at = with_frame(t, [&](Where w) {
			const crucible::Frame& f = Threads::saved(t).frame;
			to_regs(f, r);
			if (w == Where::Restartable && !kFlaws.rewound_unseen) {
				r.pc = crucible::frame_call_pc(f);
			}
			seen = see(t);
		});
		switch (at) {
		case Where::Moving:
			return KAOS_BUSY;
		case Where::Running:
		case Where::Exited:
			return KAOS_NOT_STOPPED;
		default:
			return KAOS_OK;
		}
	}
	// Only where nothing else is going to write them: a call's answer is.
	static uint32_t regs_set(ThreadSlot& t, const kaos_regs& r, Seen& seen)
	{
		bool written = false;
		(void)with_frame(t, [&](Where w) {
			written = w == Where::Created || w == Where::Parked || w == Where::Fault;
			if (written) {
				seen = see(t);
				from_regs(r, Threads::saved(t).frame);
				t.exit_kind = uint8_t(crucible::ExitKind::Full);
			}
		});
		return written ? KAOS_OK : KAOS_NOT_STOPPED;
	}

	// kaos_regs has the pc first (§3.2). These two are all that knows.
	static void to_regs(const crucible::Frame& f, kaos_regs& r)
	{
		crucible::frame_to_gregs(f, std::span<uint64_t, 32>(&r.pc, 32));
	}
	static void from_regs(const kaos_regs& r, crucible::Frame& f)
	{
		crucible::frame_from_gregs(f, std::span<const uint64_t, 32>(&r.pc, 32));
		crucible::frame_edited(f);
	}

  private:
	using Life = obj::TicketGuard<W>;
	using Guard = obj::TicketGuard<W>;
	static constexpr DebugFlaws kFlaws = debug_flaws_of<W>();

	// Under the life lock.
	static uint32_t begin(DomainSlot& d, const Walk& walk)
	{
		if (walk.koid != 0) {
			const ThreadSlot& t = Threads::thread_at(walk.thread);
			// On this list still: a thread that left it has no neighbours and is not the only one.
			if (Threads::koid_of(t) == walk.koid && Threads::state(t) != State::Exited &&
			    (t.domain_prev != 0 || d.threads == walk.thread)) {
				return walk.thread;
			}
		}
		return d.threads;
	}
	// One that has yet to be born, or has ended, is none.
	static void pin(ThreadSlot& t, Pinned& out)
	{
		const uint64_t gen = obj::generation(W::load(&t.header.state, Order::relaxed));
		obj::PinResult got;
		while ((got = P::objects().try_pin(t.header, gen)) == obj::PinResult::limit) {
		}
		if (got == obj::PinResult::pinned) {
			out = Pinned(&P::objects(), &t.header, gen, 0, uint8_t(obj::Kind::thread));
		}
	}

	// Its frame's lock is held.
	static Seen see(ThreadSlot& t)
	{
		const sched::WaitRecord& r = sched::wait_record(t);
		const crucible::Frame& f = Threads::saved(t).frame;
		return {uint32_t(r.wait_kind), r.wait_serial, crucible::frame_flags(f),
		        crucible::frame_cause(f)};
	}
	// `then` with where the thread is, while its frame is still; not if it is Moving, Running or
	// Exited. Twice at most: a thread that comes and goes is Moving.
	template <class Fn> static Where with_frame(ThreadSlot& t, Fn&& then)
	{
		for (uint32_t tries = 0; tries < 2; tries++) {
			const uint64_t ref = W::load(&sched::wait_record(t).blocked_ref, Order::acquire);
			if (ref == 0) {
				return off_queue(t, then);
			}
			Where w = Where::Moving;
			{
				const Guard g(&Sched::queue_lock(ref), obj::kRankObject);
				if (!kFlaws.ref_trusted &&
				    W::load(&sched::wait_record(t).blocked_ref, Order::relaxed) != ref) {
					continue; // it has moved
				}
				w = classify(t, ref);
				if (!kFlaws.frame_unlocked) {
					then(w);
				}
			}
			if (kFlaws.frame_unlocked) {
				W::fence(Order::seq_cst); // a step of its own, for the models
				then(w);
			}
			return w;
		}
		return Where::Moving;
	}
	static Where classify(ThreadSlot& t, uint64_t ref)
	{
		if (ref == Sched::park_ref(t)) {
			return Where::Parked;
		}
		if (sched::wait_record(t).wait_kind == WaitKind::Restartable) {
			return Where::Restartable;
		}
		return sched::KCall(sched::wait_record(t).kcall) == sched::KCall::Fault ? Where::Fault
		                                                                        : Where::Committed;
	}
	template <class Fn> static Where off_queue(ThreadSlot& t, Fn&& then)
	{
		if (Threads::state(t) == State::Created) {
			const Guard g(&t.lock, obj::kRankObject); // start's
			if (Threads::state(t) == State::Created) {
				then(Where::Created);
				return Where::Created;
			}
		}
		switch (Threads::state(t)) {
		case State::Running:
			return Where::Running;
		case State::Exited:
			return Where::Exited;
		default:
			return Where::Moving;
		}
	}
};

} // namespace kaos::core::debug
