// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The user support page (LLD-02.1 §4.9).
#include "support.hpp"

#include "entropy.hpp"
#include "facts/facts.hpp"
#include "harts.hpp"
#include "kmem.hpp"
#include "kspace.hpp"
#include "kworld.hpp"
#include "time.hpp"
#include "trap_kernel.hpp"

#include <kaos/abi/version.h>
#include <kaos/memory/frame.hpp>
#include <support_words.hpp>

namespace kaos::crucible {
namespace {

constexpr u64 kMemoryPeriod = 250'000'000; // ns

constinit u32 g_frame = 0;
constinit u64 g_counted = 0;

constexpr u64 when(bool holds, u64 bit)
{
	return holds ? bit : 0;
}

struct IsaBit {
	boot::Ext ext;
	u32 bit;
};
constexpr IsaBit kIsaBits[] = {
    {boot::Ext::zba, KAOS_ISA_ZBA},       {boot::Ext::zbb, KAOS_ISA_ZBB},
    {boot::Ext::zbs, KAOS_ISA_ZBS},       {boot::Ext::zicbom, KAOS_ISA_ZICBOM},
    {boot::Ext::zicboz, KAOS_ISA_ZICBOZ}, {boot::Ext::zicbop, KAOS_ISA_ZICBOP},
    {boot::Ext::zicond, KAOS_ISA_ZICOND}, {boot::Ext::zihintpause, KAOS_ISA_ZIHINTPAUSE},
    {boot::Ext::zawrs, KAOS_ISA_ZAWRS},   {boot::Ext::zfh, KAOS_ISA_ZFH},
    {boot::Ext::zfa, KAOS_ISA_ZFA},       {boot::Ext::zacas, KAOS_ISA_ZACAS},
    {boot::Ext::zalasr, KAOS_ISA_ZALASR}, {boot::Ext::zkt, KAOS_ISA_ZKT},
    {boot::Ext::zkr, KAOS_ISA_ZKR},       {boot::Ext::zbc, KAOS_ISA_ZBC},
    {boot::Ext::zvkt, KAOS_ISA_ZVKT},
};

// What every started hart has and user mode may use.
u64 isa_common(const boot::BootFacts& f, const CacheFacts& cache)
{
	u64 isa = ~u64(0);
	for (u32 h = 0; h < f.hart_count; h++) {
		const boot::HartFacts& hart = f.harts[h];
		if (hart.core >= layout::MAX_CORES || (started_cores() >> hart.core & 1) == 0) {
			continue;
		}
		u64 mine = KAOS_ISA_RV64GC;
		for (const IsaBit& b : kIsaBits) {
			mine |= hart.ext.has(b.ext) ? b.bit : 0U;
		}
		isa &= mine;
	}
	isa |= when(g_vlenb != 0, KAOS_ISA_V);
	isa &= cache.cbom_block != 0 && cache.user_clean_flush ? ~u64(0) : ~u64(KAOS_ISA_ZICBOM);
	isa &= cache.cboz_block != 0 && cache.user_zero ? ~u64(0) : ~u64(KAOS_ISA_ZICBOZ);
	return isa;
}

u64 platform_flags(const boot::BootFacts& f, const CacheFacts& cache)
{
	const boot::HartFacts& hart = f.harts[f.boot_index];
	u64 p = KAOS_PLAT_USER_RDTIME;
	p |= when(hart.mmu >= 48, KAOS_PLAT_SV48);
	p |= when(cache.svpbmt, KAOS_PLAT_SVPBMT);
	p |= when(g_svinval, KAOS_PLAT_SVINVAL);
	p |= when(hart.ext.has(boot::Ext::svadu), KAOS_PLAT_SVADU);
	p |= when(timer_sstc(), KAOS_PLAT_SSTC);
	p |= when(f.intc.kind == boot::IntcKind::AiaMsi, KAOS_PLAT_AIA);
	p |= when(cache.coherent_dma, KAOS_PLAT_DMA_COHERENT);
	return p;
}

} // namespace

kaos_support_page& support()
{
	return *static_cast<kaos_support_page*>(phys_to_virt(mem::pa_of(g_frame)));
}

void support_alloc()
{
	g_frame = frame_alloc(true);
	if (g_frame == 0) {
		kpanic("no frame for the support page", 0);
	}
}

void support_init(const boot::BootFacts& f, const CacheFacts& cache)
{
	kaos_support_page& p = support();
	const core::time::Clock clock = core_clock().clock();
	const u64 up = started_cores();
	p.magic = KAOS_SUPPORT_MAGIC;
	p.abi_version = KAOS_ABI_VERSION;
	p.page_size = PAGE_SIZE;
	p.paging_mode = g_vm_mode == VmMode::Sv48 ? 48 : 39;
	p.user_va_min = KAOS_USER_VA_MIN;
	p.user_va_end = sv::user_top(g_vm_mode == VmMode::Sv48 ? 4 : 3);
	p.support_page_va = layout::support_page(g_vm_mode);
	p.timebase_hz = clock.hz;
	p.ticks_to_ns_mult = clock.mult;
	p.ticks_to_ns_shift = clock.shift;
	p.cores_online = u32(__builtin_popcountll(up));
	p.isa_common = isa_common(f, cache);
	p.platform_flags = platform_flags(f, cache);
	p.cbom_block_size = cache.cbom_block;
	p.cboz_block_size = cache.cboz_block;
	p.user_cbo = u32(when(cache.user_clean_flush, KAOS_USER_CBO_CLEAN) |
	                 when(cache.user_clean_flush, KAOS_USER_CBO_FLUSH) |
	                 when(cache.user_zero, KAOS_USER_CBO_ZERO));
	p.dma_fence = cache.coherent_dma       ? KAOS_DMA_FENCE_COHERENT
	              : cache.user_clean_flush ? KAOS_DMA_FENCE_CBO_CLEAN
	                                       : KAOS_DMA_FENCE_SYSCALL;
	p.entropy_credited = entropy().credited >= kCreditedSeed ? 1 : 0;
	p.vlenb_min = u32(g_vlenb);
	p.core_class_count = 1;
	for (u32 i = 0; i < layout::MAX_CORES; i++) {
		if ((up >> i & 1) != 0) {
			p.core_to_hart[i] = u32(core_record(i).hartid);
		}
	}
	p.core_class[0].isa = p.isa_common;
	p.core_class[0].vlenb = p.vlenb_min;
	p.core_class[0].capacity = 1024;
	p.core_class[0].efficiency = 1024;
	p.core_class[0].cbom_block_size = p.cbom_block_size;
	support_tick(core_clock().now());
}

bool support_map(sv::Space& s)
{
	KernelPhys ph;
	FrameTables al;
	return sv::map(s, ph, al, layout::support_page(g_vm_mode), mem::pa_of(g_frame), PAGE_SIZE,
	               sv::ProtR, sv::Attr::Cached, 0, false) == sv::Status::ok;
}

void user_leaf_free(u64 entry)
{
	const u32 pfn = u32(entry >> 12);
	if (pfn != g_frame) {
		frame_free(pfn);
	}
}

void support_tick(u64 now_ns)
{
	if (g_counted != 0 && now_ns - g_counted < kMemoryPeriod) {
		return;
	}
	g_counted = now_ns;
	core::publish_memory<KernelWorld>(support(), frames_total(), frames_free(), now_ns);
}

} // namespace kaos::crucible
