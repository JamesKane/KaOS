// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A fault that memory cannot resolve (LLD-02.7 §4.12, LLD-02.1 §3.5): the thread calls what its
// domain's faults go to, and waits for the verdict. Nothing bound, nobody there or no answer, and
// the domain ends: a thread is never left on a fault that no one will look at. A domain that is
// ending already has no more faults: the thread only ends.
//
// A thread may serve the faults of its own domain. Its own fault then waits for itself, so what it
// runs must not fault.
#pragma once

#include "paging.hpp"

namespace kaos::core::ipc {

template <IpcPlatform P> class Faults
{
  public:
	using DomainSlot = object::DomainSlot;
	using Status = obj::Status;

	static void init() { Ipc<P>::kernel_answer[uint8_t(KCall::Fault)] = answered; }

	// `to`: an Endpoint or a Badge, null: nothing. The caller pins the domain.
	static Status bind(DomainSlot& d, const obj::Resolved* to)
	{
		if (to == nullptr) {
			Threads::faults_to(d, 0, 0, 0);
			return Status::ok;
		}
		typename Ipc<P>::Session there{};
		if (const Status s = Ipc<P>::session_of(to->kind, to->index, to->gen, there);
		    s != Status::ok) {
			return s;
		}
		typename Ipc<P>::Pinned p;
		if (const Status s = P::objects().pin_named(*to, p); s != Status::ok) {
			return s;
		}
		if (const Status s = P::objects().add_ref(*p.obj); s != Status::ok) {
			return s;
		}
		if ((object::Kinds<W>::counted_right(to->kind) & KAOS_RIGHT_CALL) != 0) {
			if (const Status s = P::objects().side_add(*p.obj); s != Status::ok) {
				P::objects().release_ref(*p.obj, to->gen);
				return s;
			}
		}
		// A dying domain takes it too, and lets it go again at its end.
		Threads::faults_to(d, to->kind, to->index, to->gen);
		return Status::ok;
	}

	// The current thread's fault. It is resolved, or the thread is no longer the caller's: it waits
	// or ends. `report`: of one that ends its domain.
	template <class Report>
	static void fault(uint32_t core, ThreadSlot& t, const crucible::Cause& c, Report&& report)
	{
		uint64_t kind = kind_of(c.fault), flags = 0;
		if (c.translation) {
			switch (Paging<P>::fault(core, t, c.address, c.access)) {
			case vm::Fault::Resolved:
				return;
			case vm::Fault::Unmapped:
				break;
			case vm::Fault::Permission:
				kind = KAOS_FAULT_PERMISSION;
				break;
			case vm::Fault::NoMemory:
				kind = KAOS_FAULT_BUS;
				flags = KAOS_FAULT_F_OOM;
				break;
			case vm::Fault::Limit:
				kind = KAOS_FAULT_BUS;
				flags = KAOS_FAULT_F_LIMIT;
				break;
			case vm::Fault::Bus:
			case vm::Fault::Pager:
				kind = KAOS_FAULT_BUS;
				break;
			}
		}
		DomainSlot& d = Threads::domain_at(t.domain);
		// Of a domain that was ended its threads run on for a moment, and calls fail that did not
		// fail before. What comes of that is no news of the program.
		if (object::life_of(d) != object::Life::live) {
			Sched::exit_self(t, int64_t(KAOS_EXIT_FAULT));
			return;
		}
		typename Ipc<P>::Session to{};
		if (bound(d, to)) {
			const bool memory = kind != KAOS_FAULT_ILLEGAL && kind != KAOS_FAULT_BREAKPOINT;
			if (memory) {
				flags |= c.access == crucible::Access::Write     ? uint64_t{KAOS_FAULT_F_WRITE}
				         : c.access == crucible::Access::Execute ? uint64_t{KAOS_FAULT_F_FETCH}
				                                                 : 0;
				flags |= crucible::sv::user_range(d.space, c.address & ~(mem::kPageSize - 1),
				                                  mem::kPageSize)
				             ? uint64_t{KAOS_FAULT_F_USER_WINDOW}
							 : 0;
			}
			crucible::Frame& f = Threads::saved(t).frame;
			uint64_t words[KAOS_KMSG_FAULT_WORDS];
			words[KAOS_FAULT_W_KOID] = W::load(&t.header.koid, sync::Order::relaxed);
			words[KAOS_FAULT_W_KIND] = kind;
			words[KAOS_FAULT_W_ADDRESS] = memory ? c.address : 0;
			words[KAOS_FAULT_W_PC] = crucible::frame_pc(f);
			words[KAOS_FAULT_W_SP] = crucible::frame_sp(f);
			words[KAOS_FAULT_W_SYNDROME0] = crucible::frame_cause(f);
			words[KAOS_FAULT_W_SYNDROME1] =
			    kind == KAOS_FAULT_ILLEGAL ? crucible::frame_tval(f) : 0;
			words[KAOS_FAULT_W_FLAGS] = flags;
			if (Ipc<P>::kernel_call(core, t, to.index, to.gen, to.badge, KCall::Fault,
			                        KAOS_KMSG_FAULT, words, KAOS_KMSG_FAULT_WORDS) == KAOS_OK) {
				return;
			}
		}
		report();
		end_domain(t, KAOS_EXIT_FAULT);
	}

  private:
	using W = typename P::W;
	using Threads = sched::Threads<P>;
	using Sched = sched::Scheduler<P>;

	// The ABI's kinds are the Crucible's, but for the two it has no number for.
	static constexpr uint64_t kind_of(crucible::FaultKind k)
	{
		switch (k) {
		case crucible::FaultKind::ControlFlow:
			return KAOS_FAULT_ILLEGAL;
		case crucible::FaultKind::HardwareError:
			return KAOS_FAULT_BUS;
		default:
			return uint64_t(k);
		}
	}
	static bool bound(DomainSlot& d, typename Ipc<P>::Session& to)
	{
		uint8_t kind;
		uint32_t index;
		uint64_t gen;
		{
			const obj::TicketGuard<W> g(&d.header.lock, obj::kRankLife);
			kind = d.fault_kind;
			index = d.fault_index;
			gen = d.fault_gen;
		}
		return gen != 0 && Ipc<P>::session_of(kind, index, gen, to) == Status::ok;
	}
	// The domain of a thread the caller owns, and with it the thread.
	static void end_domain(ThreadSlot& t, uint64_t code)
	{
		(void)Sched::Reap::kill(Threads::domain_at(t.domain), int64_t(code));
		Sched::exit_self(t, int64_t(code));
	}
	// The verdict, on whatever core has it. The caller wakes the thread.
	static void answered(ThreadSlot& t, uint32_t status, uint64_t tag, const uint64_t* words,
	                     uint32_t n)
	{
		if (status != KAOS_OK) {
			end_domain(t, KAOS_EXIT_FAULT);
			return;
		}
		if (tag == KAOS_VERDICT_RESUME) {
			return;
		}
		if (tag == KAOS_VERDICT_RESUME_AT && n >= 3) {
			crucible::Frame& f = Threads::saved(t).frame;
			crucible::frame_pc(f) = words[0];
			crucible::frame_sp(f) = words[1];
			crucible::frame_arg(f, 0) = words[2];
			return;
		}
		if (tag == KAOS_VERDICT_KILL_THREAD && n >= 1) {
			Sched::exit_self(t, int64_t(words[0]));
			return;
		}
		end_domain(t, tag == KAOS_VERDICT_KILL_DOMAIN && n >= 1 ? words[0] : KAOS_EXIT_BAD_VERDICT);
	}
};

} // namespace kaos::core::ipc
