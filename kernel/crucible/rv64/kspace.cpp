// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// User address spaces on RV64: see kspace.hpp.
#include "kspace.hpp"

#include "boot.hpp"
#include "harts.hpp"
#include "intc.hpp"
#include "time.hpp"

namespace kaos::crucible {

bool g_svinval;

namespace {
constinit KernelTlbPlatform g_platform{};
u64 g_asid_lock;

u64 satp_mode()
{
	return g_vm_mode == VmMode::Sv48 ? SATP_MODE_SV48 : SATP_MODE_SV39;
}
} // namespace

constinit KernelTlb g_tlb{g_platform};

// §4.9: no fence on an ordinary switch (entries are ASID-tagged, kernel entries G); a core that
// just joined the space fences its ASID.
void switch_space(u64 root_pa, u16 asid, bool join_fence)
{
	const u64 satp = satp_mode() | (u64(asid) << SATP_ASID_SHIFT) | (root_pa >> 12);
	asm volatile("csrw satp, %0" : : "r"(satp) : "memory");
	if (join_fence) {
		asm volatile("sfence.vma zero, %0" : : "r"(u64(asid)) : "memory");
	}
}

void switch_kernel()
{
	switch_space(kernel_root().root_pa, core::mm::ASID_KERNEL, false);
}

// §4.5: by address, or the whole ASID; Svinval's form where the hart has it.
void tlb_flush(u16 asid, const u64* va, u32 n, bool all)
{
	const u64 a = asid;
	if (all) {
		asm volatile("sfence.vma zero, %0" : : "r"(a) : "memory");
		return;
	}
	if (g_svinval) {
		asm volatile(".option push\n\t.option arch, +svinval\n\tsfence.w.inval\n\t.option pop" ::
		                 : "memory");
		for (u32 i = 0; i < n; i++) {
			asm volatile(
			    ".option push\n\t.option arch, +svinval\n\tsinval.vma %0, %1\n\t.option pop"
			    :
			    : "r"(va[i]), "r"(a)
			    : "memory");
		}
		asm volatile(".option push\n\t.option arch, +svinval\n\tsfence.inval.ir\n\t.option pop" ::
		                 : "memory");
		return;
	}
	for (u32 i = 0; i < n; i++) {
		asm volatile("sfence.vma %0, %1" : : "r"(va[i]), "r"(a) : "memory");
	}
}

void tlb_flush_global(const u64* va, u32 n, bool all)
{
	if (all) {
		tlb_flush_all();
		return;
	}
	for (u32 i = 0; i < n; i++) {
		asm volatile("sfence.vma %0, zero" : : "r"(va[i]) : "memory");
	}
}

void tlb_flush_all()
{
	asm volatile("sfence.vma zero, zero" ::: "memory");
}

// §4.6: write all ones to satp.ASID and count what sticks.
u32 probe_asid_bits()
{
	u64 old, got;
	asm volatile("csrr %0, satp" : "=r"(old));
	const u64 probe = old | (u64(0xFFFF) << SATP_ASID_SHIFT);
	asm volatile("csrw satp, %1\n\tcsrr %0, satp\n\tcsrw satp, %2\n\tsfence.vma zero, zero"
	             : "=&r"(got)
	             : "r"(probe), "r"(old)
	             : "memory");
	return u32(__builtin_popcountll((got >> SATP_ASID_SHIFT) & 0xFFFF));
}

u32 KernelTlbPlatform::self()
{
	Core* c;
	asm("mv %0, tp" : "=r"(c));
	return u32(c->index);
}

core::mm::CoreTlb& KernelTlbPlatform::core_tlb(u32 core)
{
	static_assert(sizeof(core::mm::CoreTlb) <= sizeof(Core::tlb_));
	return *reinterpret_cast<core::mm::CoreTlb*>(core_record(core).tlb_);
}

u64 KernelTlbPlatform::started()
{
	return started_cores();
}

void KernelTlbPlatform::lock()
{
	KernelWorld::lock(&g_asid_lock);
}
void KernelTlbPlatform::unlock()
{
	KernelWorld::unlock(&g_asid_lock);
}

#if KAOS_DEBUG
namespace {
constinit bool g_answering[layout::MAX_CORES]; // each core its own
}
bool KernelTlbPlatform::skip_fence()
{
	if (g_skip_fences == SkipFences::Answers) {
		return g_answering[self()];
	}
	return g_skip_fences == SkipFences::ButCore0s && self() != 0;
}
void KernelTlbPlatform::answering(bool on)
{
	g_answering[self()] = on;
}
#endif

core::mm::ShootReq& KernelTlbPlatform::req(u32 core)
{
	static_assert(sizeof(core::mm::ShootReq) <= sizeof(Core::req_));
	return *reinterpret_cast<core::mm::ShootReq*>(core_record(core).req_);
}

u64 KernelTlbPlatform::leave_root()
{
	switch_kernel();
	return kernel_root().root_pa;
}

void KernelTlbPlatform::send_ipi(u64 targets, bool icache_only)
{
	crucible::send_ipi(targets, icache_only ? IpiKind::IcacheSync : IpiKind::Shootdown);
}

u64 KernelTlbPlatform::wait_begin()
{
	return KAOS_DEBUG ? core_clock().now() : 0;
}

// Every target answers within one kernel step (LLD-01.5 §4.7), so a long wait is a kernel bug.
// Ten seconds and not one: QEMU's harts are the host's threads, and a busy host stops them.
void KernelTlbPlatform::wait_step([[maybe_unused]] u64 began, [[maybe_unused]] u64 targets)
{
	poll_stop();
	cpu_relax();
#if KAOS_DEBUG
	constexpr u64 kWatchdog = 10'000'000'000;
	if (core_clock().now() - began > kWatchdog) {
		u64 silent = 0;
		for (u64 m = targets; m != 0; m &= m - 1) {
			const u32 i = u32(__builtin_ctzll(m));
			if (KernelWorld::load(&core_tlb(i).shoot_in, sync::Order::relaxed) >> self() & 1) {
				silent |= u64{1} << i;
			}
		}
		kpanic("a shootdown was not answered by cores", silent);
	}
#endif
}

void poll_remote_work()
{
	g_tlb.answer_remote();
	poll_stop();
	cpu_relax();
}

void tlb_init(u32 asid_bits, u32 cores)
{
	g_tlb.init(asid_bits, cores);
}

void seal_upper_half()
{
	g_upper_sealed = true;
}

sv::Status space_create(sv::Space& s, u32 domain)
{
	KernelPhys ph;
	FrameTables al;
	const sv::KRoot k = kernel_root();
	const sv::Status st = sv::space_init(s, ph, al, k, domain);
#if KAOS_DEBUG
	if (st == sv::Status::ok) {
		if (const u32 i = sv::upper_half_mismatch(s, ph, k); i != sv::kPtes) {
			kpanic("UPPER_HALF_COPY entry", i);
		}
	}
#endif
	return st;
}

void space_destroy(sv::Space& s, void (*free_leaf)(u64 entry))
{
	KernelPhys ph;
	FrameTables al;
	sv::Gather g;
	const u64 top = sv::user_top(s.levels);
	for (u64 va = layout::USER_BASE; va < top;) {
		const sv::StepResult r = sv::unmap(s, ph, al, va, top - va, g);
		if (r.st != sv::Status::ok) { // whole leaves only: nothing to split, no table to refuse
			kpanic("space_destroy", va);
		}
		g_tlb.finish(g, al, s.domain, free_leaf);
		va = r.next;
	}
	g_tlb.teardown(s);
	sv::release_space(s, ph, al);
}

} // namespace kaos::crucible
