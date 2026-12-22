// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel core's platform on RV64: see kthreads.hpp.
#include "kthreads.hpp"

#include "console.hpp"
#include "time.hpp"

namespace kaos::crucible {

static_assert(core::EntryPlatform<KernelPlatform>);

void threads_init()
{
	KernelThreads::init();
}

void KernelPlatform::call(u32, ThreadSlot&, Frame& f)
{
	core::answer(f, KAOS_UNSUPPORTED); // the dispatch is M5.calls'
}

void KernelPlatform::on_timer(u32)
{
	(void)core_clock().take();
}

// Fault messages are M10's: a fault ends its thread.
void KernelPlatform::on_fault(u32 core, ThreadSlot& t, const Cause& c)
{
	console::printf("KaOS fault: core %u thread %llu kind %u at 0x%016llx pc 0x%016llx\n", core,
	                static_cast<unsigned long long>(t.header.koid), u32(c.fault),
	                static_cast<unsigned long long>(c.address),
	                static_cast<unsigned long long>(frame_pc(KernelThreads::saved(t).frame)));
	ctx_leave(this_core(), t);
	this_core().current = 0;
	KernelThreads::thread_exited(t);
}

void KernelPlatform::schedule(u32)
{
	if (ThreadSlot* t = current(0)) {
		exit_to_user(this_core(), *t, ExitKind::Full);
	}
	kpanic("no thread to run", 0); // the run queues are M5.sched's
}

} // namespace kaos::crucible
