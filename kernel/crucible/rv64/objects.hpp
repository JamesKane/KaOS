// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel's objects (LLD-02.3 §4.15, §8.3; LLD-01.1 §4.6 step 13): the arenas committed from
// the boot profile in KVA_ARENAS, the object kernel over the hardware's atomics, and the debug
// kernel's self-test on every core.
#pragma once

#include "kworld.hpp"
#include "object/kinds.hpp"

#include <kaos/object/kernel.hpp>

namespace kaos::boot {
struct BootFacts;
class Report;
} // namespace kaos::boot

namespace kaos::crucible {

void charge_frames(u32 domain, std::int64_t n); // kspace.hpp

struct KernelObjectWorld : KernelWorld {
#if defined(KAOS_OBJECT_FLAW) // Image-flaw-pins: the self-test's control
	static constexpr object::PinFlaws pin_flaws{.free_ignoring_pins = true};
#endif
	static u64 table_frame_alloc() { return frame_alloc(true); }
	static void* table_frame(u64 pfn) { return phys_to_virt(mem::pa_of(u32(pfn))); }
	static void table_frame_free(u64 pfn) { frame_free(u32(pfn)); }
	static void table_frame_charge(u32 domain, std::int64_t n) { charge_frames(domain, n); }
	static u64 pin_limit() { return g_pin_limit; }
	static u32 core() { return u32(this_core().index); }
	static void spin() { poll_remote_work(); } // a ticket lock's wait

	static u64 g_pin_limit; // 0xFFFF - (2 x cores + 1), set by objects_init
};
using KernelKinds = core::object::Kinds<KernelObjectWorld>;
using ObjectKernel = object::Kernel<KernelObjectWorld, KernelKinds>;
static_assert(object::ObjectWorld<KernelObjectWorld>);
static_assert(object::DebugWorld<KernelObjectWorld> == bool(KAOS_DEBUG));

extern ObjectKernel g_objects;
inline object::KoidBlock& core_koids()
{
	return *reinterpret_cast<object::KoidBlock*>(this_core().koids_);
}

// Step 13, before the upper half is sealed: the profile from the facts, its checks (a failure
// panics with the check's name), the arenas' frames, and the report's ARENA and OBJECTS entries.
void objects_init(const boot::BootFacts& f, boot::Report& report);
u64 objects_committed(); // the arenas' bytes, whole frames

// After the secondaries are up: every core works on objects of every kind for 200 ms, with the
// debug checks on. Prints the arenas' statistics; panics if a check fails. Debug kernels only.
#if KAOS_DEBUG
void objects_selftest(const boot::BootFacts& f);
#else
inline void objects_selftest(const boot::BootFacts&)
{
}
#endif

} // namespace kaos::crucible
