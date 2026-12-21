// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// early_map (LLD-01.1 §4.2): runs at the load address with the MMU off, in .text.boot.
// Compiled alone with -O2 -fno-jump-tables -fno-stack-protector (kernel/CMakeLists.txt); every
// address is taken PC-relative, so it is the physical one. check-boot-relocs holds it to that.
#include "boot.hpp"
#include "early_map.hpp"

using namespace kaos::crucible;

// The static tables (§4.2 step 4), first in .bss, each 4 KiB aligned.
#define PAGETABLE [[gnu::section(".bss.pagetables")]] alignas(4096)
extern "C" {
PAGETABLE u64 g_kernel_root[early::PTES];
PAGETABLE u64 g_image_l1[early::PTES];
PAGETABLE u64 g_image_l0[early::PTES * early::IMAGE_L0_TABLES];
PAGETABLE u64 g_trampoline_root[early::PTES];
EarlyResult g_early_result;
}

namespace {

// The MMU is off: a physical address is a pointer.
struct DirectPhys {
    [[gnu::always_inline]] u32 read_be32(u64 pa)
    {
        return __builtin_bswap32(*reinterpret_cast<const volatile u32*>(pa));
    }
};

[[gnu::always_inline]] inline u64 pa_of(const void* p) { return reinterpret_cast<u64>(p); }

}  // namespace

extern "C" [[gnu::section(".text.boot")]] u64 early_map(u64 load_pa, u64 dtb_pa, EarlyResult* out)
{
    const early::Image img{
        .load_pa = load_pa,
        .size = pa_of(__image_end) - pa_of(__image_start),
        .text_end = pa_of(__text_end) - pa_of(__image_start),
        .rodata_end = pa_of(__rodata_end) - pa_of(__image_start),
    };
    const early::Tables t{
        .root = g_kernel_root,
        .image_l1 = g_image_l1,
        .image_l0 = g_image_l0,
        .trampoline = g_trampoline_root,
        .root_pa = pa_of(g_kernel_root),
        .image_l1_pa = pa_of(g_image_l1),
        .image_l0_pa = pa_of(g_image_l0),
    };
    DirectPhys phys;
    return early::map(img, t, dtb_pa, out, phys, KAOS_DEBUG != 0);
}
