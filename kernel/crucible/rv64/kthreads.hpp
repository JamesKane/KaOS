// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel core's platform on RV64: what kernel/core's templates (threads.hpp, scheduler.hpp,
// enter.hpp) ask of the frame allocator, the address spaces, the core records, the clock and the
// trap path.
#pragma once

#include "first.hpp"
#include "intc.hpp"
#include "kspace.hpp"
#include "objects.hpp"
#include "support.hpp"
#include "time.hpp"
#include "trap_kernel.hpp"

#include <enter.hpp>
#include <kaos/abi/structs.h>
#include <sched/scheduler.hpp>
#include <wait/addr.hpp>

namespace kaos::crucible {

struct KernelPlatform {
	using W = KernelObjectWorld;
	static ObjectKernel& objects() { return g_objects; }

	// Frames (LLD-01.2 §3.3, §3.4).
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
		if (crucible::space_create(s, domain) != sv::Status::ok) {
			return false;
		}
		if (!support_map(s)) {
			space_destroy(s);
			return false;
		}
		return true;
	}
	static void space_destroy(sv::Space& s) { crucible::space_destroy(s, user_leaf_free); }
	static void charge_frames(u32 domain, std::int64_t n) { crucible::charge_frames(domain, n); }

	// The mappings' (LLD-02.4).
	using F = KernelFrameWorld;
	static KernelPhys phys() { return {}; }
	static FrameTables tables() { return {}; }
	static KernelTlb& tlb() { return g_tlb; }
	static bool unmap_all(core::object::DomainSlot& d);
	static void reaped(const core::object::DomainSlot& d) { first_program_reaped(d); }
	static const u64* support_words(const sv::Space& s, u64 va); // null: `va` is not in that page
	static void step_abandon(ThreadSlot& t);

	static void domain_empty(core::object::DomainSlot& d);

	// The upcall's.
	static ThreadSlot* current(u32) { return reinterpret_cast<ThreadSlot*>(this_core().current); }
	static void call(u32 core, ThreadSlot& t, Frame& f);
	static void on_timer(u32 core);
	static void on_report();                       // LLD-02.7 §4.7
	static void on_interrupt(u32, const Cause&) {} // trap_user has dispatched it
	static void on_fault(u32 core, ThreadSlot& t, const Cause& c);
	[[noreturn]] static void schedule(u32 core);

	// The scheduler's.
	static core::sched::SchedCore& sched_core(u32 core)
	{
		static_assert(sizeof(core::sched::SchedCore) == sizeof(Core::sched_) &&
		              core::sched::kSchedCoreOffset == CORE_SCHED);
		return *reinterpret_cast<core::sched::SchedCore*>(core_record(core).sched_);
	}
	static u64 started() { return started_cores(); }
	static u64 now_ns() { return core_clock().now(); }
	static void timer_arm(u64 ns) { core_clock().arm(ns); }
	static void kick(u32 core) { send_ipi(u64(1) << core, IpiKind::Kick); }
	static void set_current(u32, ThreadSlot* t) { this_core().current = reinterpret_cast<uptr>(t); }
	static void save(u32, ThreadSlot& t) { ctx_leave(this_core(), t); }
	[[noreturn]] static void resume(u32 core, ThreadSlot& t)
	{
#if KAOS_DEBUG
		count_switch(core, t);
#else
		(void)core;
#endif
		const auto k = ExitKind(t.exit_kind);
		t.exit_kind = u8(ExitKind::Full);
		exit_to_user(this_core(), t, k);
	}
	static bool idle(u32 core);
	static void poll(u32 core);
	static kaos_core_load& load(u32 core) { return support().core_load[core]; }
	static void write_exit_word(ThreadSlot& t);

	// The calls'.
	static object::KoidBlock& koids(u32) { return core_koids(); }
	static bool copy_in(void* k, u64 va, u64 n);
	static bool copy_out(u64 va, const void* k, u64 n);
	static u32 log_write(u64 va, u64 n);
	static core::wait::Buckets& wait_buckets(); // LLD-02.9 §4.7
	// The hardware objects' (LLD-02.6): hw.cpp, and the lines in intc.cpp.
	static bool svpbmt();
	static bool window_allowed(u64 pa, u64 bytes);
	static bool system_reset_works();
	static void system_reset(u32 type);
	static void clock_set(u64 seconds, u64 nanoseconds);
	static void stream_over(u64 device_id, bool coherent);
	static bool stream_facts(u64 device_id, core::hw::Reach& reach);
	static bool stream_hidden(u64 device_id);
	static bool console_covers(u64 pa, u64 bytes);
	static void console_yield();
	static void console_resume();
	static u64 lease_quiesce_ns();
	static void platform_fb(kaos_platform_fb& fb);
	static core::intc::Status line_bind(u32 source, u32 owner, u64 gen, u32& core);
	static core::intc::Status msi_bind(u32 wanted, u32 owner, u64 gen, u32& core, u32& source,
	                                   u64& address);
	static void line_ack(u32 source, bool open);
	static void line_mask(u32 source);
	static void line_open(u32 source);
	static void line_kill(u32 source);
	static void line_unbind(u32 source);
	// Messages (LLD-02.2).
	static u64* message_words(u32 pfn) { return static_cast<u64*>(phys_to_virt(mem::pa_of(pfn))); }
	static void message_page_drop(u32 pfn);
	static void ipc_end(ThreadSlot& t);
#if KAOS_DEBUG
	static void answered(u64 number, u64 op, Frame& f); // before anyone else can have the thread
	// Of each core, at the support page's 0xC00: the calls made on it, and how often it went on
	// with another thread than the last (LLD-02.2 §8.3).
	static u64* counts(u32 core)
	{
		return reinterpret_cast<u64*>(support().reserved4) + 2 * u64{core};
	}
	static void count_call(u32 core) { count(counts(core)[0]); }
	static void count_switch(u32 core, const ThreadSlot& t);
	static void count(u64& n) { __atomic_store_n(&n, n + 1, __ATOMIC_RELAXED); } // its own core's
	static bool reclaim_starves(); // the test's control: nothing puts a reclaim thread ahead
	static bool sync_ignored();    // the test's control: every wake is placed as if nothing blocked
#endif
};
#if KAOS_DEBUG
extern bool g_sync_ignored; // kaos.test.sync=none
#endif
using KernelThreads = core::sched::Threads<KernelPlatform>;
using KernelSched = core::sched::Scheduler<KernelPlatform>;

// Step 13, for hw.cpp: the facts, which stay.
void hw_init(const boot::BootFacts& f);

// The kinds' hooks and every core's reclaim thread. After harts_start and objects_selftest, which
// uses the kinds bare.
void threads_init();

#if KAOS_DEBUG
// The scheduler's self-test takes its program's calls before the dispatch. True: it was one.
using TestCall = bool (*)(u32 core, ThreadSlot&, Frame&);
void set_test_call(TestCall fn);
// Starts its threads; they report when core 0 has gone on into the scheduler.
void sched_selftest(const boot::BootFacts& f);
// Prepares the call self-test; the scheduler's starts it at its end.
void calls_selftest(const boot::BootFacts& f);
void calls_selftest_start();
// The memory self-test, started by the calls'.
void vm_selftest(const boot::BootFacts& f);
void vm_selftest_start();
#else
inline void vm_selftest(const boot::BootFacts&)
{
}
inline void calls_selftest(const boot::BootFacts&)
{
}
inline void sched_selftest(const boot::BootFacts&)
{
}
#endif

} // namespace kaos::crucible
