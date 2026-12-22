// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel core's platform on RV64: see kthreads.hpp.
#include "kthreads.hpp"

#include "console.hpp"
#include "entropy.hpp"

#include <calls.hpp>
#include <kaos/abi/version.h>

#if KAOS_TRAP_FLAWS
extern "C" kaos::crucible::u32 g_trap_flaw;
#endif

namespace kaos::crucible {

static_assert(core::EntryPlatform<KernelPlatform>);
static_assert(core::CallPlatform<KernelPlatform>);

using KernelVm = core::vm::Vm<KernelPlatform>;
using KernelWait = core::wait::Wait<KernelPlatform>;
using KernelAddrWait = core::wait::AddrWait<KernelPlatform>;
using KernelIpc = core::ipc::Ipc<KernelPlatform>;
using KernelPaging = core::ipc::Paging<KernelPlatform>;
using KernelFaults = core::ipc::Faults<KernelPlatform>;

#if KAOS_DEBUG
constinit bool g_sync_ignored = false;
#endif

namespace {
// §4.17 for the kernel's copies: a page that is not there yet is filled and the copy done again,
// whole. Another thread may unmap what one try filled, so the tries have an end.
template <class Copy, class Fill> bool copy_with_faults(u64 va, u64 n, Copy copy, Fill fill)
{
	if (!user_range_ok(va, n)) {
		return false;
	}
	for (u64 tries = n / PAGE_SIZE + 8; tries != 0; tries--) {
		const CopyResult r = copy();
		if (r.status == 0) {
			return true;
		}
		if (!fill(r.address, (r.status & 2) != 0 ? Access::Write : Access::Read)) {
			return false;
		}
	}
	return false;
}
bool fill_for_call(u64 va, Access access)
{
	return KernelPaging::copy_fault(*KernelPlatform::current(0), va, access);
}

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

core::wait::Buckets& KernelPlatform::wait_buckets()
{
	static constinit core::wait::Buckets b{};
	return b;
}

void threads_init()
{
	const u32 threads = KernelPlatform::objects().arenas[u8(object::Kind::thread)]->capacity;
	const u32 n = core::wait::bucket_count(threads);
	const u32 p = frames_alloc(n * sizeof(core::wait::WaitBucket) / PAGE_SIZE);
	if (p == 0) {
		kpanic("no frames for the address waits", n);
	}
	KernelPlatform::wait_buckets() = {
	    static_cast<core::wait::WaitBucket*>(phys_to_virt(mem::pa_of(p))), n,
	    entropy_wait_secret()};
	KernelSched::init();
	KernelVm::init();
	KernelWait::init();
	KernelAddrWait::init();
	core::wait::Doorbell<KernelPlatform>::init();
	core::hw::Hw<KernelPlatform>::init();
	KernelIpc::init();
	KernelPaging::init();
	KernelFaults::init();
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
	core::Calls<KernelPlatform>::dispatch(core, t, f);
}

#if KAOS_DEBUG
void KernelPlatform::answered(u64 number, u64 op, Frame& f)
{
#if KAOS_TRAP_FLAWS
	if (g_trap_flaw == 11 && number == KAOS_SYS_CAP_INFO && frame_result(f, 0) == KAOS_OK) {
		frame_result(f, 0) = KAOS_BUSY; // a status no call-status table has
	}
#endif
	note_status(number, op, frame_result(f, 0));
}
void KernelPlatform::count_switch(u32 core, const ThreadSlot& t)
{
	static constinit const ThreadSlot* last[layout::MAX_CORES]{};
	if (last[core] != &t) {
		last[core] = &t;
		count(counts(core)[1]);
	}
}
bool KernelPlatform::reclaim_starves()
{
#if KAOS_TRAP_FLAWS
	return g_trap_flaw == 14;
#else
	return false;
#endif
}
bool KernelPlatform::sync_ignored()
{
	return g_sync_ignored;
}
#endif

void KernelPlatform::message_page_drop(u32 pfn)
{
	KernelVm::drop_page(pfn);
}
void KernelPlatform::ipc_end(ThreadSlot& t)
{
	KernelIpc::thread_end(t);
}

void KernelPlatform::on_timer(u32 core)
{
	(void)core_clock().take();
	KernelSched::on_timer(core);
	if (core == 0) {
		support_tick(core_clock().now());
	}
}

void charge_frames(u32 domain, std::int64_t n)
{
	if (domain != 0) {
		(void)KernelWorld::fetch_add(&KernelThreads::domain_at(domain).frames_used, u64(n),
		                             sync::Order::relaxed);
	}
}

void KernelPlatform::domain_empty(core::object::DomainSlot& d)
{
#if KAOS_TRAP_FLAWS
	if (g_trap_flaw == 12) { // the control: nobody hears that a dying domain has no thread left
		return;
	}
#endif
	KernelSched::Reap::kick(d);
}
bool KernelPlatform::unmap_all(core::object::DomainSlot& d)
{
	return KernelVm::teardown_step(d);
}
void KernelPlatform::step_abandon(ThreadSlot& t)
{
	core::hw::Hw<KernelPlatform>::step_abandon(t);
}

bool KernelPlatform::copy_in(void* k, u64 va, u64 n)
{
	return copy_with_faults(va, n, [&] { return copy_from_user(k, va, n); }, fill_for_call);
}
bool KernelPlatform::copy_out(u64 va, const void* k, u64 n)
{
	return copy_with_faults(va, n, [&] { return copy_to_user(va, k, n); }, fill_for_call);
}

void KernelPlatform::on_fault(u32 core, ThreadSlot& t, const Cause& c)
{
	KernelFaults::fault(core, t, c, [&] {
		console::printf("KaOS fault: core %u thread %llu kind %u at 0x%016llx pc 0x%016llx\n", core,
		                static_cast<unsigned long long>(t.header.koid), u32(c.fault),
		                static_cast<unsigned long long>(c.address),
		                static_cast<unsigned long long>(frame_pc(KernelThreads::saved(t).frame)));
	});
}
const u64* KernelPlatform::support_words(const sv::Space& s, u64 va)
{
	(void)s; // it is in every domain's
	return (va & ~(PAGE_SIZE - 1)) == layout::support_page(g_vm_mode)
	           ? reinterpret_cast<const u64*>(&support())
			   : nullptr;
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
		core::object::DomainSlot& d = KernelThreads::domain_at(t.domain);
		g_tlb.enter_space(d.space);
		// Its thread has ended: it waits for no pager.
		(void)copy_with_faults(
		    t.exit_word, 4, [&] { return copy_to_user(t.exit_word, &one, 4); },
		    [&](u64 va, Access access) {
			    return KernelVm::fault(d, va, access) == core::vm::Fault::Resolved;
		    });
		KernelAddrWait::wake_all(d, t.exit_word);
	}
}

// Whole, or not at all: the text is here before any of it goes out.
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
