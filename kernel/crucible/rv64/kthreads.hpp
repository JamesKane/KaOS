// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel core's platform on RV64: what kernel/core's templates (threads.hpp, enter.hpp) ask
// of the frame allocator, the address spaces, the core records and the trap path.
#pragma once

#include "kspace.hpp"
#include "objects.hpp"
#include "trap_kernel.hpp"

#include <enter.hpp>

namespace kaos::crucible {

struct KernelPlatform {
	using W = KernelObjectWorld;
	static ObjectKernel& objects() { return g_objects; }

	// Frames (LLD-01.2 §3.3, §3.4), charged to nobody until LLD-02.4's budgets (M6.objects).
	static u64 context_alloc() { return frame_alloc(true); }
	static void context_free(u64 pfn) { frame_free(u32(pfn)); }
	static ThreadContext* context_at(u64 pfn)
	{
		return static_cast<ThreadContext*>(phys_to_virt(pfn << 12));
	}
	static u64 context_pfn(u64 va) { return dmap_pa(va) >> 12; }
	static u64 vlenb() { return g_vlenb; }
	static u64 vec_frames() { return (vec_area_bytes() + PAGE_SIZE - 1) / PAGE_SIZE; }
	static u64 vec_alloc() { return frames_alloc(vec_frames()); }
	static void vec_free(u64 pfn) { frames_release(u32(pfn), vec_frames()); }

	static bool space_create(sv::Space& s, u32 domain)
	{
		return crucible::space_create(s, domain) == sv::Status::ok;
	}
	static void space_destroy(sv::Space& s)
	{
		crucible::space_destroy(s, [](u64 e) { frame_free(u32(e >> 12)); });
	}
	static void domain_empty(core::object::DomainSlot&) {} // the reap is M11's

	// The upcall's.
	static ThreadSlot* current(u32) { return reinterpret_cast<ThreadSlot*>(this_core().current); }
	static void call(u32 core, ThreadSlot& t, Frame& f);
	static void on_timer(u32 core);
	static void on_interrupt(u32, const Cause&) {} // trap_user has dispatched it
	static void on_fault(u32 core, ThreadSlot& t, const Cause& c);
	[[noreturn]] static void schedule(u32 core);
};
using KernelThreads = core::sched::Threads<KernelPlatform>;

// The kinds' hooks. After objects_selftest, which uses the kinds bare.
void threads_init();

} // namespace kaos::crucible
