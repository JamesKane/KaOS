// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A fault on a thread, and a page its pager has (LLD-02.4 §4.17, LLD-02.2 §4.11). The thread asks
// for the page and waits. On RESUME its instruction runs again, and asks again if the page is
// still not there. On anything else it runs again too, with a mark: the next hole is a bus fault.
//
// A kernel copy finds such a page in the middle of a call, which cannot wait there. The call fails
// BAD_ADDRESS with the address on record; `retry_call` then has the page brought and the call made
// again from its start. So a call must not have changed anything when a copy of its can fail.
#pragma once

#include "ipc.hpp"

namespace kaos::core::ipc {

template <IpcPlatform P> class Paging
{
  public:
	static void init() { Ipc<P>::kernel_answer[uint8_t(KCall::Page)] = answered; }

	// A user access of `t`'s. Resolved: it is, or `t` waits and is no longer the caller's. Pager:
	// it wants a page that no pager will bring.
	static vm::Fault fault(uint32_t core, ThreadSlot& t, uint64_t va, crucible::Access access)
	{
		vm::PageWanted want{};
		const vm::Fault f = Vm::fault(domain(t), va, access, &want);
		return f == vm::Fault::Pager && !refused(t, va) && ask(core, t, va, want)
		           ? vm::Fault::Resolved
				   : f;
	}

	// The same for a kernel copy of the current thread's call: it never waits.
	static bool copy_fault(ThreadSlot& t, uint64_t va, crucible::Access access)
	{
		const vm::Fault f = Vm::fault(domain(t), va, access);
		if (f == vm::Fault::Pager && !refused(t, va)) {
			sched::ipc_of(t).copy_wants =
			    page_of(va) | kWanted | (access == crucible::Access::Write ? kForWrite : 0);
		}
		return f == vm::Fault::Resolved;
	}
	// A call that failed BAD_ADDRESS. True: for a page that is there now or is being brought. The
	// call is made again, and `t` is no longer the caller's.
	static bool retry_call(uint32_t core, ThreadSlot& t, crucible::Frame& f)
	{
		const uint64_t want = std::exchange(sched::ipc_of(t).copy_wants, 0);
		if (want == 0) {
			return false;
		}
		const uint64_t pc = crucible::frame_pc(f);
		crucible::frame_rewind_call(f);
		if (fault(core, t, page_of(want),
		          (want & kForWrite) != 0 ? crucible::Access::Write : crucible::Access::Read) ==
		    vm::Fault::Resolved) {
			return true;
		}
		crucible::frame_pc(f) = pc;
		return false;
	}

  private:
	using W = typename P::W;
	using Vm = vm::Vm<P>;
	static constexpr uint64_t kWanted = 1, kForWrite = 2; // copy_wants
	static constexpr uint64_t kRefused = 1;               // page_asked

	static object::DomainSlot& domain(ThreadSlot& t)
	{
		return sched::Threads<P>::domain_at(t.domain);
	}
	static constexpr uint64_t page_of(uint64_t va) { return va & ~(mem::kPageSize - 1); }
	// Whether this page was asked for and refused just now. The mark is for the instruction that
	// runs again: if that found the page after all, the mark must not meet a later hole.
	static bool refused(ThreadSlot& t, uint64_t va)
	{
		return std::exchange(sched::ipc_of(t).page_asked, 0) == (page_of(va) | kRefused);
	}
	static bool ask(uint32_t core, ThreadSlot& t, uint64_t va, const vm::PageWanted& want)
	{
		typename Ipc<P>::Session to{};
		// Its own memory's pager would wait for itself.
		if (Ipc<P>::session_of(want.pager.kind, want.pager.index, want.pager.gen, to) !=
		        obj::Status::ok ||
		    to.owner == t.domain) {
			return false;
		}
		const uint64_t words[KAOS_KMSG_PAGE_WORDS] = {
		    W::load(&t.header.koid, sync::Order::relaxed), want.page,
		    want.write ? uint64_t{KAOS_KMSG_PAGE_WRITE} : 0};
		sched::ipc_of(t).page_asked = page_of(va);
		return Ipc<P>::kernel_call(core, t, to.index, to.gen, to.badge, KCall::Page, KAOS_KMSG_PAGE,
		                           words, KAOS_KMSG_PAGE_WORDS) == KAOS_OK;
	}
	static void answered(ThreadSlot& t, uint32_t status, uint64_t tag, const uint64_t* /*words*/,
	                     uint32_t /*n*/)
	{
		if (status != KAOS_OK || tag != KAOS_PAGE_RESUME) {
			sched::ipc_of(t).page_asked |= kRefused;
		}
	}
};

} // namespace kaos::core::ipc
