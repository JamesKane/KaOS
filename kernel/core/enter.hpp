// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The upcall (LLD-01.2 §4.8, LLD-01.8 §5.1 "Traps"): every trap from user mode comes here with
// its cause and the frame of the thread that took it, and every way out goes through the
// scheduler. `P` is the kernel over its Crucible: the RV64 kernel's, or a test's over
// Crucible-Host.
//
// On RV64 the way out never returns here: the scheduler ends in exit_to_user or the idle loop.
// On the host, resuming a thread records it and returns, and so does this.
#pragma once

#include "sched/threads.hpp"

#include <concepts>
#include <crucible/context.hpp>
#include <kaos/abi/status.h>

namespace kaos::core {

template <class P>
concept EntryPlatform =
    sched::ThreadPlatform<P> &&
    requires(uint32_t core, sched::ThreadSlot& t, crucible::Frame& f, const crucible::Cause& c) {
	    { P::current(core) } -> std::same_as<sched::ThreadSlot*>; // the thread that trapped
	    { P::call(core, t, f) } -> std::same_as<void>;
	    { P::on_timer(core) } -> std::same_as<void>;
	    { P::on_interrupt(core, c) } -> std::same_as<void>; // software and external
	    { P::on_fault(core, t, c) } -> std::same_as<void>;
	    { P::schedule(core) } -> std::same_as<void>;
    };

template <EntryPlatform P>
void enter(uint32_t core, const crucible::Cause& cause, crucible::Frame& f)
{
	sched::ThreadSlot* t = P::current(core);
	using W = typename P::W;
	KAOS_WORLD_ASSERT(W, t != nullptr && &sched::Threads<P>::saved(*t).frame == &f);
	switch (cause.kind) {
	case crucible::TrapKind::Call:
		if constexpr (requires { P::count_call(core); }) {
			P::count_call(core);
		}
		P::call(core, *t, f);
		break;
	case crucible::TrapKind::Timer:
		P::on_timer(core);
		break;
	case crucible::TrapKind::Software:
	case crucible::TrapKind::External:
		P::on_interrupt(core, cause);
		break;
	case crucible::TrapKind::Fault:
		P::on_fault(core, *t, cause);
		break;
	case crucible::TrapKind::Ignore:
		break;
	}
	P::schedule(core);
}

// A call's answer: a0 the status, a1-a4 the results, zero unless the call is OK (LLD-02.1 §2.3).
inline void answer(crucible::Frame& f, uint64_t status, uint64_t r1 = 0, uint64_t r2 = 0,
                   uint64_t r3 = 0, uint64_t r4 = 0)
{
	const bool ok = status == KAOS_OK;
	crucible::frame_result(f, 0) = status;
	crucible::frame_result(f, 1) = ok ? r1 : 0;
	crucible::frame_result(f, 2) = ok ? r2 : 0;
	crucible::frame_result(f, 3) = ok ? r3 : 0;
	crucible::frame_result(f, 4) = ok ? r4 : 0;
}

} // namespace kaos::core
