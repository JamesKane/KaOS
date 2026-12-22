// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel core's platform on RV64: see kthreads.hpp.
#include "kthreads.hpp"

#include "console.hpp"

namespace kaos::crucible {

static_assert(core::EntryPlatform<KernelPlatform>);
static_assert(core::sched::SchedPlatform<KernelPlatform>);

namespace {
// The support page's part (K.60) until M5.calls maps it for the user.
constinit kaos_core_load g_core_load[layout::MAX_CORES]{};
#if KAOS_DEBUG
constinit TestCall g_test_call = nullptr;
#endif
} // namespace

void threads_init()
{
	KernelSched::init();
	for (u64 m = started_cores(); m != 0; m &= m - 1) {
		const u32 core = u32(__builtin_ctzll(m));
		if (const auto s = KernelSched::reclaim_thread_create(core, core_koids());
		    s != object::Status::ok) {
			kpanic("no reclaim thread", u64(s));
		}
	}
}

#if KAOS_DEBUG
void set_test_call(TestCall fn)
{
	__atomic_store_n(&g_test_call, fn, __ATOMIC_RELEASE);
}
#endif

void KernelPlatform::call([[maybe_unused]] u32 core, [[maybe_unused]] ThreadSlot& t, Frame& f)
{
#if KAOS_DEBUG
	if (const TestCall fn = __atomic_load_n(&g_test_call, __ATOMIC_ACQUIRE);
	    fn != nullptr && fn(core, t, f)) {
		return;
	}
#endif
	core::answer(f, KAOS_UNSUPPORTED); // the dispatch is M5.calls'
}

void KernelPlatform::on_timer(u32 core)
{
	(void)core_clock().take();
	KernelSched::on_timer(core);
}

// Fault messages are M10's: a fault ends its thread.
void KernelPlatform::on_fault(u32 core, ThreadSlot& t, const Cause& c)
{
	console::printf("KaOS fault: core %u thread %llu kind %u at 0x%016llx pc 0x%016llx\n", core,
	                static_cast<unsigned long long>(t.header.koid), u32(c.fault),
	                static_cast<unsigned long long>(c.address),
	                static_cast<unsigned long long>(frame_pc(KernelThreads::saved(t).frame)));
	KernelSched::exit_self(t, -1);
}

void KernelPlatform::schedule(u32 core)
{
	KernelSched::schedule(core);
	kpanic("the scheduler returned", core);
}

// What an interrupt would have brought: S-mode takes none (LLD-01.2 §4.5).
void KernelPlatform::poll(u32 core)
{
	g_tlb.answer_remote();
	const u64 sip = read_sip();
	intc_dispatch(sip);
	if (sip & SIP_STIP) {
		on_timer(core);
	}
}

// SIE is 0: an interrupt only wakes wfi, and one that is pending already keeps it from sleeping, so
// nothing sent before it is missed.
bool KernelPlatform::idle(u32 core)
{
	idle_work(core);
	g_tlb.answer_remote(); // never sleep on a request (LLD-01.5 §4.7)
	asm volatile("wfi");
	poll(core);
	return true;
}

kaos_core_load& KernelPlatform::load(u32 core)
{
	return g_core_load[core];
}

// §4.10: the thread may never have run here, so its space may not be the one loaded.
void KernelPlatform::write_exit_word(ThreadSlot& t)
{
	const u32 one = 1;
	if (t.exit_word % 4 == 0 && user_range_ok(t.exit_word, 4)) {
		g_tlb.enter_space(KernelThreads::domain_at(t.domain).space);
		(void)copy_to_user(t.exit_word, &one, 4);
	}
}

} // namespace kaos::crucible
