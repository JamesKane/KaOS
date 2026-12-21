// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Core 0's record, the stack protector, and kernel_main. kernel_main proves the entry (it runs
// in the upper half on the boot stack and says where it was loaded), then runs LLD-01.1 §4.6's
// steps 2-9: the devicetree and command line, the VM mode, the direct map, the blob copy and the
// frame table. It checks them and prints one line; then the trap path (M2.trap) and its self-test,
// which prints its own line and parks. M1.console brings the console and the boot lines of steps
// 1-3.
#include "boot.hpp"
#include "facts/facts.hpp"
#include "kmem.hpp"
#include "sbi_early.hpp"
#include "kspace.hpp"
#include "trap_kernel.hpp"
#include "trap_selftest.hpp"

#include <span>

using namespace kaos::crucible;

namespace {

constinit kaos::boot::BootFacts g_facts{};

void line(const char* k, u64 v)
{
    sbi_early::puts(k);
    sbi_early::puthex(v);
}

// The memory self-test: the direct map translates and holds, a frame goes round the allocator,
// and the blob's copy is readable through the direct map.
const char* memory_selftest(const BootMemory& bm)
{
    struct Ph {
        u64* table(u64 pa) { return static_cast<u64*>(phys_to_virt(pa)); }
        u64 take_table() { return 0; }
    } ph;
    const auto t = sv::ktranslate(kernel_root(), ph, dmap_va(bm.load_pa));
    if (!t.ok || t.pa != bm.load_pa || (t.pte & (PTE_W | PTE_G)) != (PTE_W | PTE_G) || (t.pte & PTE_X))
        return "dmap-translate";
    if (sv::ktranslate(kernel_root(), ph, layout::KVA_EARLY).ok) return "early-window";
    const u32 p = frame_alloc(true);
    if (p == 0) return "frame-alloc";
    auto* w = reinterpret_cast<volatile u64*>(dmap_va(u64(p) << 12));
    for (u32 i = 0; i < 512; i++)
        if (w[i] != 0) return "frame-zero";
    for (u32 i = 0; i < 512; i++) w[i] = 0x9e3779b97f4a7c15ull * (i + p);
    for (u32 i = 0; i < 512; i++)
        if (w[i] != 0x9e3779b97f4a7c15ull * (i + p)) return "frame-pattern";
    frame_free(p);
    return "ok";
}

}  // namespace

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

    // Steps 2 and 3: the devicetree, through the early window, and the command line.
    const auto* dtb = reinterpret_cast<const u8*>(g_early_result.dtb_va);
    const u32 dtb_size = __builtin_bswap32(*reinterpret_cast<const u32*>(dtb + 4));
    const auto pr = kaos::boot::parse(std::span<const u8>(dtb, dtb_size), boot_hart, g_facts);
    if (pr.error != kaos::boot::Error::Ok) kpanic(kaos::boot::error_name(pr.error), pr.detail);
    g_facts.dtb_pa = dtb_pa;
    g_facts.dtb_size = dtb_size;
    kaos::boot::parse_options(kstd::StrView(g_facts.cmdline, g_facts.cmdline_len), g_facts.opt);

    // Steps 4 to 9.
    const u64 image_size = u64(__image_end - __image_start);
    const BootMemory bm = boot_memory(g_facts, load_pa, image_size);
    const u32 copy_magic =
        __builtin_bswap32(*reinterpret_cast<const volatile u32*>(dmap_va(g_facts.dtb_copy_pa)));
    sbi_early::puts(g_vm_mode == VmMode::Sv48 ? "KaOS memory: sv48" : "KaOS memory: sv39");
    line(" dmap=", g_dmap_va_base);
    line(" dmap_pa=", g_dmap_pa_base);
    line(" ranges=", bm.dmap_ranges);
    line(" dmap_bytes=", bm.dmap_bytes);
    line(" tables=", bm.boot_tables);
    line(" window=", bm.window_slots);
    line(" boot_pages=", bm.boot_pages);
    line(" frames=", bm.frames_total);
    line(" free=", bm.frames_free);
    line(" copy_magic=", copy_magic);
    sbi_early::puts(" selftest=");
    sbi_early::puts(memory_selftest(bm));
    sbi_early::puts("\r\n");

    // M2.trap: the trap path's stack words, the CMO and Svpbmt probes, vlenb, then the trap
    // self-test in U-mode (it prints its line and parks).
    trap_init(g_core0);
    const auto& hart = g_facts.harts[g_facts.boot_index];
    const CacheFacts cache = cache_probe(g_facts);
    cache::set_facts(cache);
    probe_vlenb(hart.ext.has(kaos::boot::Ext::v));

    // M3.tables: the ASID probe and allocator; the upper half is sealed before the first user
    // space (LLD-01.5 §4.6, §4.8; boot step 13's place).
    g_svinval = hart.ext.has(kaos::boot::Ext::svinval);
    tlb_init(1);
    seal_upper_half();
    trap_selftest(g_core0, g_facts, cache);
}

}
