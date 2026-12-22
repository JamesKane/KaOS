// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// User address spaces on RV64 (LLD-01.5 §4.6-§4.9, §5.1): the Crucible TLB routines (the only
// instructions), the kernel's binding of core::mm::Tlb, space_create and space_destroy. Tables come
// from frame_alloc, charged to the space's domain.
#pragma once

#include "core_offsets.hpp"
#include "kmem.hpp"
#include "kworld.hpp"

#include <mm/tlb.hpp>

namespace kaos::crucible {

// §5.1.
void switch_space(u64 root_pa, u16 asid, bool join_fence);
void switch_kernel(); // the kernel's root, ASID_KERNEL
void tlb_flush(u16 asid, const u64* va, u32 n, bool all);
void tlb_flush_global(const u64* va, u32 n, bool all);
void tlb_flush_all();
u32 probe_asid_bits();
extern bool g_svinval;

struct KernelPhys {
	u64* table(u64 pa) { return static_cast<u64*>(phys_to_virt(pa)); }
};
void charge_frames(u32 domain, std::int64_t n); // LLD-02.4 §4.14: its frames_used; 0: nobody's
struct FrameTables {
	u64 take(u32 domain)
	{
		const u32 p = frame_alloc(true);
		if (p != 0) {
			charge_frames(domain, 1);
		}
		return u64(p) << 12;
	}
	void give(u32 domain, u64 pa)
	{
		charge_frames(domain, -1);
		frame_free(u32(pa >> 12));
	}
};

// The platform of core::mm::Tlb on RV64.
struct KernelTlbPlatform {
	using W = KernelWorld;
	static constexpr u32 ASID_BITS_MAX = core::mm::ASID_NUMBER_BITS;
	u32 self();
	core::mm::CoreTlb& core_tlb(u32 core);
	core::mm::ShootReq& req(u32 core);
	u64 started();
	void switch_space(u64 root, u16 asid, bool join) { crucible::switch_space(root, asid, join); }
	void tlb_flush(u16 asid, const u64* va, u32 n, bool all)
	{
		if (!skip_fence()) {
			crucible::tlb_flush(asid, va, n, all);
		}
	}
	void tlb_flush_global(const u64* va, u32 n, bool all)
	{
		if (!skip_fence()) {
			crucible::tlb_flush_global(va, n, all);
		}
	}
	void tlb_flush_all() { crucible::tlb_flush_all(); }
	void icache_sync_local() { asm volatile("fence.i" ::: "memory"); }
	u64 leave_root();
	void lock();
	void unlock();
	void send_ipi(u64 targets, bool icache_only);
	u64 wait_begin();
	void wait_step(u64 began, u64 targets);
	void answered(u32) {}
#if KAOS_DEBUG
	void answering(bool on);
#endif

  private:
#if KAOS_DEBUG
	bool skip_fence(); // the controls' (g_skip_fences)
#else
	static constexpr bool skip_fence() { return false; }
#endif
};

using KernelTlb = core::mm::Tlb<KernelTlbPlatform>;
extern KernelTlb g_tlb;

// Boot: the allocator from core 0's probe (LLD-01.5 §4.6), then the seal (§4.8, boot step 13).
void tlb_init(u32 asid_bits, u32 cores);
void seal_upper_half();

// §4.8: a root with the kernel's entries; the debug build checks the copy (`sv_upper_half`).
sv::Status space_create(sv::Space& s, u32 domain);
// §4.8: unmaps the user window, takes the space off every core and frees its tables; each leaf
// frame goes to `free_leaf` (a sv::frame_entry). Nothing maps in the space or runs in it any more.
void space_destroy(sv::Space& s, void (*free_leaf)(u64 entry));

#if KAOS_DEBUG
// Every core's flushes against every other's, a rollover under load, and a kernel mapping's change:
// prints `KaOS shoot:`. After intc_selftest, before any user space.
void shoot_selftest(const boot::BootFacts& f, u32 asid_bits);
// The controls of the tests that would see a stale translation: which fences are left out.
enum class SkipFences : u8 {
	None,
	Answers,   // a core's for another
	ButCore0s, // every one of the other cores'
};
extern SkipFences g_skip_fences;
#else
inline void shoot_selftest(const boot::BootFacts&, u32)
{
}
#endif

} // namespace kaos::crucible
