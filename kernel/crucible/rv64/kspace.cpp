// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// User address spaces on RV64: see kspace.hpp.
#include "kspace.hpp"

#include "boot.hpp"
#include "sbi_early.hpp"

namespace kaos::crucible {

bool g_svinval;

namespace {
constinit KernelTlbPlatform g_platform{};
u32 g_asid_lock;

u64 satp_mode() { return g_vm_mode == VmMode::Sv48 ? SATP_MODE_SV48 : SATP_MODE_SV39; }
}  // namespace

constinit KernelTlb g_tlb{g_platform};

// §4.9: no fence on an ordinary switch (entries are ASID-tagged, kernel entries G); a core that
// just joined the space fences its ASID.
void switch_space(u64 root_pa, u16 asid, bool join_fence)
{
    const u64 satp = satp_mode() | (u64(asid) << SATP_ASID_SHIFT) | (root_pa >> 12);
    asm volatile("csrw satp, %0" : : "r"(satp) : "memory");
    if (join_fence) asm volatile("sfence.vma zero, %0" : : "r"(u64(asid)) : "memory");
}

void switch_kernel() { switch_space(kernel_root().root_pa, core::mm::ASID_KERNEL, false); }

// §4.5: by address, or the whole ASID; Svinval's form where the hart has it.
void tlb_flush(u16 asid, const u64* va, u32 n, bool all)
{
    const u64 a = asid;
    if (all) {
        asm volatile("sfence.vma zero, %0" : : "r"(a) : "memory");
        return;
    }
    if (g_svinval) {
        asm volatile(".option push\n\t.option arch, +svinval\n\tsfence.w.inval\n\t.option pop" ::: "memory");
        for (u32 i = 0; i < n; i++)
            asm volatile(".option push\n\t.option arch, +svinval\n\tsinval.vma %0, %1\n\t.option pop"
                         : : "r"(va[i]), "r"(a) : "memory");
        asm volatile(".option push\n\t.option arch, +svinval\n\tsfence.inval.ir\n\t.option pop" ::: "memory");
        return;
    }
    for (u32 i = 0; i < n; i++) asm volatile("sfence.vma %0, %1" : : "r"(va[i]), "r"(a) : "memory");
}

void tlb_flush_global(const u64* va, u32 n, bool all)
{
    if (all) {
        tlb_flush_all();
        return;
    }
    for (u32 i = 0; i < n; i++) asm volatile("sfence.vma %0, zero" : : "r"(va[i]) : "memory");
}

void tlb_flush_all() { asm volatile("sfence.vma zero, zero" ::: "memory"); }

// §4.6: write all ones to satp.ASID and count what sticks.
u32 probe_asid_bits()
{
    u64 old, got;
    asm volatile("csrr %0, satp" : "=r"(old));
    const u64 probe = old | (u64(0xFFFF) << SATP_ASID_SHIFT);
    asm volatile("csrw satp, %1\n\tcsrr %0, satp\n\tcsrw satp, %2\n\tsfence.vma zero, zero"
                 : "=&r"(got) : "r"(probe), "r"(old) : "memory");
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
    if (core != 0) kpanic("core_tlb: no core", core);   // M3.harts: the per-core records
    static_assert(sizeof(core::mm::CoreTlb) <= sizeof(Core::tlb_));
    return *reinterpret_cast<core::mm::CoreTlb*>(g_core0.tlb_);
}

u64 KernelTlbPlatform::started() { return 1; }

void KernelTlbPlatform::lock()
{
    while (__atomic_exchange_n(&g_asid_lock, 1, __ATOMIC_ACQUIRE)) {
    }
}
void KernelTlbPlatform::unlock() { __atomic_store_n(&g_asid_lock, 0, __ATOMIC_RELEASE); }

void KernelTlbPlatform::flush_all_others(u64 mask) { kpanic("rollover: remote cores before M3.shoot", mask); }
void KernelTlbPlatform::shootdown(u64 mask, const sv::Gather&) { kpanic("shootdown before M3.shoot", mask); }

void tlb_init(u32 cores_online) { g_tlb.init(probe_asid_bits(), cores_online); }

void seal_upper_half() { g_upper_sealed = true; }

sv::Status space_create(sv::Space& s, u32 domain)
{
    KernelPhys ph;
    FrameTables al;
    const sv::KRoot k = kernel_root();
    const sv::Status st = sv::space_init(s, ph, al, k, domain);
#if KAOS_DEBUG
    if (st == sv::Status::ok)
        if (const u32 i = sv::upper_half_mismatch(s, ph, k); i != sv::kPtes) kpanic("UPPER_HALF_COPY entry", i);
#endif
    return st;
}

}  // namespace kaos::crucible
