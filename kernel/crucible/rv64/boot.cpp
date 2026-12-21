// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Core 0's record, the stack protector, and kernel_main. Until M1.console brings the boot order
// of LLD-01.1 §4.6, kernel_main proves the entry: it runs in the upper half on the boot stack,
// says where it was loaded, and parks.
#include "boot.hpp"
#include "sbi_early.hpp"

using namespace kaos::crucible;

extern "C" {

alignas(4096) Core g_core0;

// LLD-12.6 §4.2: the link-time canary until the entropy seed replaces it (§4.6 step 11).
uptr __stack_chk_guard = 0x5ca1ab1e5ca1ab1e;

[[noreturn]] void __stack_chk_fail()
{
    sbi_early::puts("\r\nPANIC stack smashed pc=");
    sbi_early::puthex(reinterpret_cast<uptr>(__builtin_return_address(0)));
    sbi_early::puts("\r\n");
    park_forever();
}

[[noreturn]] void kernel_main(u64 boot_hart, u64 dtb_pa, u64 load_pa)
{
    g_core0.self = reinterpret_cast<uptr>(&g_core0);
    g_core0.index = 0;
    g_core0.hartid = boot_hart;
    sbi_early::puts("\r\nKaOS entry: upper half pc=");
    sbi_early::puthex(reinterpret_cast<uptr>(&kernel_main));
    sbi_early::puts(" hart=");
    sbi_early::puthex(boot_hart);
    sbi_early::puts(" load_pa=");
    sbi_early::puthex(load_pa);
    sbi_early::puts(" dtb_pa=");
    sbi_early::puthex(dtb_pa);
    sbi_early::puts(" dtb_va=");
    sbi_early::puthex(g_early_result.dtb_va);
    sbi_early::puts(" dtb_magic=");   // read through the early window
    sbi_early::puthex(__builtin_bswap32(*reinterpret_cast<const volatile u32*>(g_early_result.dtb_va)));
    sbi_early::puts(" lottery=");
    sbi_early::puthex(g_hart_lottery);
    sbi_early::puts("\r\n");
    park_forever();
}

}
