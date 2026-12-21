// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// User address spaces on RV64 (LLD-01.5 §4.6, §4.8, §4.9, §5.1): the Crucible TLB routines (the
// only instructions), the kernel's binding of core::mm::Tlb, and space_create. Tables come from
// frame_alloc until LLD-02.4 charges them to a domain (M6.objects).
#pragma once

#include <mm/tlb.hpp>

#include "core_offsets.hpp"
#include "kmem.hpp"

namespace kaos::crucible {

// §5.1.
void switch_space(u64 root_pa, u16 asid, bool join_fence);
void switch_kernel();   // the kernel's root, ASID_KERNEL
void tlb_flush(u16 asid, const u64* va, u32 n, bool all);
void tlb_flush_global(const u64* va, u32 n, bool all);
void tlb_flush_all();
u32 probe_asid_bits();
extern bool g_svinval;

struct KernelPhys {
    u64* table(u64 pa) { return static_cast<u64*>(phys_to_virt(pa)); }
};
struct FrameTables {   // stands for LLD-02.4's charged TableAlloc
    u64 take(u32) { const u32 p = frame_alloc(true); return u64(p) << 12; }
    void give(u32, u64 pa) { frame_free(u32(pa >> 12)); }
};

// The platform of core::mm::Tlb on RV64. One core until M3.harts; the remote halves are
// M3.shoot's.
struct KernelTlbPlatform {
    u32 self();
    core::mm::CoreTlb& core_tlb(u32 core);
    u64 started();
    void switch_space(u64 root, u16 asid, bool join) { crucible::switch_space(root, asid, join); }
    void tlb_flush(u16 asid, const u64* va, u32 n, bool all) { crucible::tlb_flush(asid, va, n, all); }
    void tlb_flush_global(const u64* va, u32 n, bool all) { crucible::tlb_flush_global(va, n, all); }
    void tlb_flush_all() { crucible::tlb_flush_all(); }
    void icache_sync_local() { asm volatile("fence.i" ::: "memory"); }
    void full_fence() { asm volatile("fence rw, rw" ::: "memory"); }
    void lock();
    void unlock();
    void flush_all_others(u64 mask);
    void shootdown(u64 mask, const sv::Gather&);
};

using KernelTlb = core::mm::Tlb<KernelTlbPlatform>;
extern KernelTlb g_tlb;

// Boot: the ASID probe and the allocator (LLD-01.5 §4.6), then the seal (§4.8, boot step 13).
void tlb_init(u32 cores_online);
void seal_upper_half();

// §4.8: a root with the kernel's entries; the debug build checks the copy (`sv_upper_half`).
sv::Status space_create(sv::Space& s, u32 domain);

}  // namespace kaos::crucible
