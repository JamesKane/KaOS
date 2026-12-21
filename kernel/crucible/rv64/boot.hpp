// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Boot's symbols (LLD-01.1 §3.2, §4, §5): what the linker script, entry.S and early.cpp define
// and the rest of the kernel names.
#pragma once

#include "core_offsets.hpp"
#include "layout.hpp"

extern "C" {
// The linker script (kernel.ld.in); each 4 KiB aligned.
extern char __image_start[], __image_end[];
extern char __text_start[], __text_end[];
extern char __rodata_start[], __rodata_end[];
extern char __data_start[], __bss_start[], __bss_end[];

// entry.S.
extern kaos::crucible::u32 g_hart_lottery;   // harts that entered _start (.data)
extern char g_boot_stack[], g_boot_stack_top[];
[[noreturn]] void switch_stack(kaos::crucible::uptr top, void (*fn)());
[[noreturn]] void park_forever();

// early.cpp.
extern kaos::crucible::u64 g_kernel_root[512];
extern kaos::crucible::u64 g_image_l1[512];
extern kaos::crucible::u64 g_image_l0[512 * 16];
extern kaos::crucible::u64 g_trampoline_root[512];
extern kaos::crucible::EarlyResult g_early_result;
kaos::crucible::u64 early_map(kaos::crucible::u64 load_pa, kaos::crucible::u64 dtb_pa,
                              kaos::crucible::EarlyResult* out);

// boot.cpp: core 0's record, in .bss (its per-core slot stays unmapped, §3.3).
extern kaos::crucible::Core g_core0;
[[noreturn]] void kernel_main(kaos::crucible::u64 boot_hart, kaos::crucible::u64 dtb_pa,
                              kaos::crucible::u64 load_pa);
}
