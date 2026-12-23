// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Core 0's record, the stack protector, and kernel_main: LLD-01.1 §4.6's steps 1-14 as far as
// they exist. Step 1 is the early console and the banner (with the entry line, which proves the
// kernel runs in the upper half and says where it was loaded); steps 2-3 the devicetree and the
// command line; 4-9 the VM mode, the direct map, the blob copy and the frame table, checked and
// printed in one line, then the per-core areas and core 0's move to its own stack; 10 the kernel
// console on the stdout-path UART; 11 the trap path, the probes and the platform report's console
// summary; 12 the interrupt controller (intc.cpp); 13's arenas (objects.cpp); 14 the secondaries
// (harts.cpp). Then the trap self-test (M2.trap), which prints its own lines and parks.
#include "boot.hpp"

#include "bootimage.hpp"
#include "console.hpp"
#include "entropy.hpp"
#include "facts/facts.hpp"
#include "facts/report.hpp"
#include "first.hpp"
#include "harts.hpp"
#include "intc.hpp"
#include "kmem.hpp"
#include "kspace.hpp"
#include "ktest_kernel.hpp"
#include "kthreads.hpp"
#include "objects.hpp"
#include "panic.hpp"
#include "time.hpp"
#include "trap_kernel.hpp"
#include "trap_selftest.hpp"

#include <span>

using namespace kaos::crucible;

namespace {

constinit kaos::boot::BootFacts g_facts{};
constinit kaos::boot::Report g_report{}; // LLD-01.6 §3.4: frozen when init starts
constinit BootMemory g_boot_memory{};

#ifndef KAOS_VERSION_STR
#define KAOS_VERSION_STR "dev"
#endif

using ull = unsigned long long;

// The platform line of the console summary (LLD-01.6 §3.4): mode, RAM, cores, the interrupt
// controller, the timer, the console.
void platform_line(const BootMemory& bm)
{
	using kaos::boot::IntcKind;
	const char* intc = g_facts.intc.kind == IntcKind::Plic     ? "plic"
	                   : g_facts.intc.kind == IntcKind::AiaMsi ? "aia"
	                                                           : "none";
	console::printf("platform: %s ram %llu MiB cores %u/%u intc %s timer %s %llu Hz entropy %s "
	                "console %s\n",
	                g_vm_mode == VmMode::Sv48 ? "sv48" : "sv39",
	                ull((bm.frames_total * 4096) >> 20), g_facts.cores, g_facts.hart_count, intc,
	                timer_sstc() ? "sstc" : "sbi", ull(g_facts.timebase_hz),
	                entropy().credited >= kCreditedSeed ? "credited" : "uncredited",
	                console::sink_name(console::sink()));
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
	if (!t.ok || t.pa != bm.load_pa || (t.pte & (PTE_W | PTE_G)) != (PTE_W | PTE_G) ||
	    (t.pte & PTE_X)) {
		return "dmap-translate";
	}
	if (sv::ktranslate(kernel_root(), ph, layout::KVA_EARLY).ok) {
		return "early-window";
	}
	const u32 p = frame_alloc(true);
	if (p == 0) {
		return "frame-alloc";
	}
	auto* w = reinterpret_cast<volatile u64*>(dmap_va(u64(p) << 12));
	for (u32 i = 0; i < 512; i++) {
		if (w[i] != 0) {
			return "frame-zero";
		}
	}
	for (u32 i = 0; i < 512; i++) {
		w[i] = 0x9e3779b97f4a7c15ull * (i + p);
	}
	for (u32 i = 0; i < 512; i++) {
		if (w[i] != 0x9e3779b97f4a7c15ull * (i + p)) {
			return "frame-pattern";
		}
	}
	frame_free(p);
	return "ok";
}

[[noreturn]] void boot_core_continue();

} // namespace

namespace kaos::crucible {
[[noreturn]] void boot_finish()
{
	first_program_prepare(g_facts, g_report, g_boot_memory.log_pa);
	panic_booted();
#if KAOS_DEBUG
	char only[8] = "";
	if (!test_option(g_facts, "kaos.test.only=", only, sizeof(only)) || only[0] != 'i') {
		calls_selftest(g_facts); // before it: their code is in place at the instruction sync
		vm_selftest(g_facts);
		sched_selftest(g_facts); // the last of the three starts the first program
		stuck_report_arm(g_facts.opt.watchdog_s);
		KernelPlatform::schedule(0);
	}
#endif
	first_program_start();
	stuck_report_arm(g_facts.opt.watchdog_s);
	KernelPlatform::schedule(0);
}
} // namespace kaos::crucible

extern "C" {

alignas(4096) Core g_core0;

// LLD-12.6 §4.2: the link-time canary until step 11 replaces it with one from the entropy seed.
uptr __stack_chk_guard = 0x5ca1ab1e5ca1ab1e;

[[noreturn]] void __stack_chk_fail()
{
	const auto pc = reinterpret_cast<uptr>(__builtin_return_address(0));
	panic(PanicReason::Invariant, {.pc = pc}, nullptr, "stack smashed pc=0x%016llx", ull(pc));
}

// Whole in the image, for tools/board-run: the kernel that spoke is the one that was sent
// (LLD-12.4 §4.6). The banner has what follows the mark's 13 letters.
constexpr char kVersionMark[] = "KaOS version " KAOS_VERSION_STR;

[[noreturn]] void kernel_main(u64 boot_hart, u64 dtb_pa, u64 load_pa)
{
	g_core0.self = reinterpret_cast<uptr>(&g_core0);
	g_core0.index = 0;
	g_core0.hartid = boot_hart;
	// Until step 9: the boot stack. A panic is the end of it, so it is the emergency stack too.
	g_core0.kstack_top = reinterpret_cast<uptr>(g_boot_stack_top);
	g_core0.kstack_limit = reinterpret_cast<uptr>(g_boot_stack);
	g_core0.emergency_top = g_core0.kstack_top;
	// Step 1: the early console and the banner.
	console::early_init();
	console::printf("\nKaOS %s boot hart %llu console %s\n", kVersionMark + 13, ull(boot_hart),
	                console::sink_name(console::sink()));
	console::printf(
	    "KaOS entry: upper half pc=0x%016llx hart=0x%016llx load_pa=0x%016llx dtb_pa=0x%016llx "
	    "dtb_va=0x%016llx "
	    "dtb_magic=0x%016llx lottery=0x%016llx\n",
	    ull(reinterpret_cast<uptr>(&kernel_main)), ull(boot_hart), ull(load_pa), ull(dtb_pa),
	    ull(g_early_result.dtb_va),
	    ull(__builtin_bswap32(*reinterpret_cast<const volatile u32*>(g_early_result.dtb_va))),
	    ull(g_hart_lottery));

	// Steps 2 and 3: the devicetree, through the early window, and the command line.
	const auto* dtb = reinterpret_cast<const u8*>(g_early_result.dtb_va);
	const u32 dtb_size = __builtin_bswap32(*reinterpret_cast<const u32*>(dtb + 4));
	const auto pr =
	    kaos::boot::parse(std::span<const u8>(dtb, dtb_size), boot_hart, g_facts, &g_report);
	if (pr.error != kaos::boot::Error::Ok) {
		kpanic(kaos::boot::error_name(pr.error), pr.detail);
	}
	g_facts.dtb_pa = dtb_pa;
	g_facts.dtb_size = dtb_size;
	kaos::boot::parse_options(kstd::StrView(g_facts.cmdline, g_facts.cmdline_len), g_facts.opt);
	panic_options(g_facts);

	// Steps 4 to 9.
	const u64 image_size =
	    u64(reinterpret_cast<uptr>(__image_end) - reinterpret_cast<uptr>(__image_start));
	const BootMemory& bm = g_boot_memory = boot_memory(g_facts, load_pa, image_size, &g_report);
	console::log_init(phys_to_virt(bm.log_pa));
	const u32 copy_magic =
	    __builtin_bswap32(*reinterpret_cast<const volatile u32*>(dmap_va(g_facts.dtb_copy_pa)));
	console::printf("KaOS memory: %s dmap=0x%016llx dmap_pa=0x%016llx ranges=0x%016llx "
	                "dmap_bytes=0x%016llx tables=0x%016llx "
	                "window=0x%016llx boot_pages=0x%016llx frames=0x%016llx free=0x%016llx "
	                "copy_magic=0x%016llx selftest=%s\n",
	                g_vm_mode == VmMode::Sv48 ? "sv48" : "sv39", ull(g_dmap_va_base),
	                ull(g_dmap_pa_base), ull(bm.dmap_ranges), ull(bm.dmap_bytes),
	                ull(bm.boot_tables), ull(bm.window_slots), ull(bm.boot_pages),
	                ull(bm.frames_total), ull(bm.frames_free), ull(copy_magic),
	                memory_selftest(bm));
	console::printf("MS vm mode=%s\n", g_vm_mode == VmMode::Sv48 ? "sv48" : "sv39");

	percore_init(g_facts);
	switch_stack(g_core0.kstack_top, boot_core_continue);
}
}

namespace {

// Steps 10 on, on core 0's own stack.
[[noreturn]] void boot_core_continue()
{
	using kaos::boot::Ext;
	using kaos::boot::ReportKind;
	using kaos::boot::Severity;
	const BootMemory& bm = g_boot_memory;

	// Step 10: the kernel console.
	const auto& hart = g_facts.harts[g_facts.boot_index];
	console::kernel_init(g_facts, hart.ext.has(Ext::svpbmt));

	// Step 11: the trap path, then what this hart finds out about itself (each secondary repeats
	// these and must agree); the timer (LLD-01.4 §4.1); the ASID allocator (LLD-01.5 §4.6).
	trap_init(g_core0);
	const HartProbe probe = hart_probe(g_facts, g_facts.boot_index);
	cache::set_facts(probe.cache);
	panic_record_boot_check(g_facts, g_report);
	set_vlenb(probe.vlenb);
	timer_choose(probe.sstc);
	timer_init(g_facts.timebase_hz);
	console::printf("KaOS timer: %s\n", timer_kind());
	g_svinval = hart.ext.has(Ext::svinval);
	tlb_init(probe.asid_bits, g_facts.cores);

	entropy_gather(g_facts, g_report);
	__stack_chk_guard = entropy_canary(); // this function never returns to check the old one

	// The report: the facts, the SBI, the probes; the console summary.
	kaos::boot::report_facts(g_facts, g_report);
	console::report_boot(g_report, g_hart_lottery);
	if (hart.ext.has(Ext::sstc) && !probe.sstc) {
		g_report.add(ReportKind::ExtProbed, Severity::Degraded, u32(Ext::sstc), 0, 0,
		             "sstc listed but not usable");
	}
	g_report.add(ReportKind::Vlenb, Severity::Info, 0, 0, g_vlenb, "vlenb %llu", ull(g_vlenb));
	g_report.add(ReportKind::AsidBits, probe.asid_bits ? Severity::Info : Severity::Degraded, 0,
	             probe.asid_bits, 0, "%u ASID bits", probe.asid_bits);
	intc_init(g_facts, hart.ext.has(Ext::svpbmt)); // step 12
	intc_init_core(g_facts, g_facts.boot_index);
	objects_init(g_facts, g_report); // step 13
	hw_init(g_facts);
	platform_line(bm);
	g_report.summary(console::line_sink, nullptr);
	boot_image_check(g_facts); // step 15's first half: before anything else could write there

	// Step 13's end: the upper half is sealed before the first user space (LLD-01.5 §4.8). Then
	// the debug kernel's ktest cases (LLD-12.6 §4.7), and step 14.
	seal_upper_half();
	ktest_run(g_facts, bm);
	boot_image_claim(g_facts, bm, g_report); // step 15's second half
	support_alloc();
	harts_start(g_facts, probe, bm.load_pa, bm.image_size, g_report);
	panic_selftest(g_facts);
	intc_selftest(g_facts);
	shoot_selftest(g_facts, probe.asid_bits);
	objects_selftest(g_facts);
	support_init(g_facts, probe.cache);
	KernelSched::core_init(0);
	threads_init();
	trap_selftest(g_core0, g_facts, probe.cache);
}

} // namespace
