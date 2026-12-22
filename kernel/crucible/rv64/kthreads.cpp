// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel core's platform on RV64: see kthreads.hpp.
#include "kthreads.hpp"

#include "console.hpp"

#include <calls.hpp>
#include <kaos/abi/version.h>

#if KAOS_TRAP_FLAWS
extern "C" kaos::crucible::u32 g_trap_flaw;
#endif

namespace kaos::crucible {

static_assert(core::EntryPlatform<KernelPlatform>);
static_assert(core::CallPlatform<KernelPlatform>);

namespace {
#if KAOS_DEBUG
constinit TestCall g_test_call = nullptr;

// Every status a call has returned, printed at its first: qemu-run holds them against
// tests/abi/call-statuses.txt (LLD-02.1 §8).
void note_status(u64 number, u64 op, u64 status)
{
	static constinit u32 seen[KAOS_CALL_MAX + 1][32]{};
	if (number > KAOS_CALL_MAX || status > 31) {
		return;
	}
	const bool with_op = core::has_operation(number);
	const u32 slot = with_op ? u32(op < 31 ? op : 31) : 0;
	const u32 bit = u32(1) << status;
	if ((__atomic_fetch_or(&seen[number][slot], bit, __ATOMIC_RELAXED) & bit) == 0) {
		console::printf("KaOS status: call=%u op=%d status=%u\n", u32(number),
		                with_op ? int(slot) : -1, u32(status));
	}
}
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
#if KAOS_DEBUG
	const u64 number = frame_call_number(f), op = frame_arg(f, 0);
#endif
	core::Calls<KernelPlatform>::dispatch(core, t, f);
#if KAOS_TRAP_FLAWS
	if (g_trap_flaw == 11 && number == KAOS_SYS_CAP_INFO && frame_result(f, 0) == KAOS_OK) {
		frame_result(f, 0) = KAOS_BUSY; // a status no call-status table has
	}
#endif
#if KAOS_DEBUG
	if (number != KAOS_SYS_THREAD_EXIT) {
		note_status(number, op, frame_result(f, 0));
	}
#endif
}

void KernelPlatform::on_timer(u32 core)
{
	(void)core_clock().take();
	KernelSched::on_timer(core);
	if (core == 0) {
		support_tick(core_clock().now());
	}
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

// §4.10: the thread may never have run here, so its space may not be the one loaded.
void KernelPlatform::write_exit_word(ThreadSlot& t)
{
	const u32 one = 1;
	if (t.exit_word % 4 == 0 && user_range_ok(t.exit_word, 4)) {
		g_tlb.enter_space(KernelThreads::domain_at(t.domain).space);
		(void)copy_to_user(t.exit_word, &one, 4);
	}
}

// Whole, or not at all: the text is here before any of it goes out. The log ring is M10.panic's.
u32 KernelPlatform::log_write(u64 va, u64 n)
{
	const u32 p = frame_alloc(false);
	if (p == 0) {
		return KAOS_NO_MEMORY;
	}
	char* text = static_cast<char*>(phys_to_virt(u64(p) << 12));
	const bool ok = copy_in(text, va, n);
	if (ok) {
		console::write(text, u32(n));
	}
	frame_free(p);
	return ok ? KAOS_OK : KAOS_BAD_ADDRESS;
}

} // namespace kaos::crucible
