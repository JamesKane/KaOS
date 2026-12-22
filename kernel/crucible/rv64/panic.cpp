// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Panics: see panic.hpp. Nothing here waits for a lock, allocates, or trusts more than the stack it
// runs on and the words set at boot.
#include "panic.hpp"

#include "boot.hpp"
#include "console.hpp"
#include "facts/facts.hpp"
#include "facts/report.hpp"
#include "harts.hpp"
#include "intc.hpp"
#include "kmem.hpp"
#include "ktest_kernel.hpp"
#include "sbi.hpp"
#include "sv/space.hpp"
#include "time.hpp"

#include <crucible/barrier.hpp>

namespace kaos::crucible {
namespace {

using ull = unsigned long long;
using core::debug::Found;
using core::debug::PanicRecord;

constexpr u64 SRST_SHUTDOWN = 0, SRST_COLD = 1, SRST_WARM = 2, SRST_FAILURE = 1;

constinit u64 g_panicking = 0; // the core that panics, plus one
constinit bool g_reset = false, g_booted = false, g_srst = true;
constinit PanicRecord* g_record = nullptr; // through a mapping that reaches memory
#if KAOS_DEBUG
constinit Found g_found = Found::None;
constinit bool g_spoil = false;
#endif

void system_reset(u64 type)
{
	(void)sbi_call(EID_SRST, 0, type, SRST_FAILURE); // returns only if it cannot
}

// Out of the caches, which a reset does not write back. Without Zicbom the mapping is uncached.
void to_memory(const PanicRecord& r)
{
	cache::flush(&r, sizeof(r));
	full_fence();
}

[[noreturn]] void finish(PanicReason reason)
{
	if (!g_srst) {
		// Nothing resets this board yet: its watchdog does, with a driver (HLD-01 §4.16).
	} else if (g_reset) {
		system_reset(SRST_WARM);
		system_reset(SRST_COLD);
	} else if (reason != PanicReason::KernelTrap && reason != PanicReason::KstackOverflow) {
		system_reset(SRST_SHUTDOWN);
	}
	park_forever();
}

[[gnu::format(printf, 1, 2)]] void say(const char* fmt, ...)
{
	char line[256]; // the emergency stack has 4 KiB
	__builtin_va_list ap;
	__builtin_va_start(ap, fmt);
	const u32 n = boot::vformat(line, sizeof(line), fmt, ap);
	__builtin_va_end(ap);
	console::panic_write(line, n);
}

void say_registers(const rv64::Frame& f)
{
	for (u32 i = 0; i < 31; i += 4) {
		for (u32 k = i; k < i + 4 && k < 31; k++) {
			say("%sx%u=0x%016llx", k == i ? "  " : " ", k + 1, ull(f.x[k]));
		}
		say("\n");
	}
}

} // namespace

[[noreturn]] void panic(PanicReason reason, const PanicTrap& trap, const rv64::Frame* regs,
                        const char* fmt, ...)
{
	asm volatile("csrw sie, zero");
	const u32 core = u32(this_core().index);
	u64 none = 0;
	if (!__atomic_compare_exchange_n(&g_panicking, &none, u64{core} + 1, false, __ATOMIC_ACQ_REL,
	                                 __ATOMIC_ACQUIRE)) {
		if (none == u64{core} + 1) { // the panic itself failed
			console::panic_write("PANIC again\n", 12);
			finish(reason);
		}
		stop_this_core();
	}
	stop_others();
	char message[192];
	__builtin_va_list ap;
	__builtin_va_start(ap, fmt);
	(void)boot::vformat(message, sizeof(message), fmt, ap);
	__builtin_va_end(ap);
	say("\nPANIC %s core %u: %s\n", core::debug::panic_reason_name(reason), core, message);
	if (regs != nullptr) {
		say_registers(*regs);
	}
	if (g_record != nullptr) {
		PanicRecord& r = *g_record;
		const u32 length = console::log_tail(r.text, sizeof(r.text));
		core::debug::panic_seal(r, reason, core, core_clock().now(), trap, length);
#if KAOS_DEBUG
		if (g_spoil) {
			r.text[length / 2] = char(r.text[length / 2] ^ 1);
		}
#endif
		to_memory(r);
	}
	finish(reason);
}

[[noreturn]] void kpanic(const char* what, u64 a)
{
	panic(g_booted ? PanicReason::Invariant : PanicReason::Boot, {}, nullptr, "%s 0x%016llx", what,
	      ull(a));
}

[[noreturn]] void kpanic3(const char* what, const char* file, u64 line, const char* detail)
{
	panic(PanicReason::Assert, {}, nullptr, "%s %s:%u %s", what, file, u32(line), detail);
}

void panic_options(const boot::BootFacts& f)
{
	const boot::Options& opt = f.opt;
	g_srst = !f.srst_broken;
	g_reset = opt.panic_reset == 1;
}
void panic_booted()
{
	g_booted = true;
}

void panic_record_boot_check(const boot::BootFacts& f, boot::Report& report)
{
	const u64 pa = f.panic_record_pa;
	const CacheFacts& cache = cache::facts();
	if (pa == 0 || (cache.cbom_block == 0 && !cache.svpbmt)) {
		return; // nowhere to keep one: the console is the only report (HLD-01 §4.15)
	}
	const u64 attr = cache.cbom_block != 0 ? 0 : sv::PBMT_NC << sv::PTE_PBMT_SHIFT;
	const uptr va = kmap_device(pa, PAGE_SIZE, PTE_KERN_RW | attr);
	if (va == 0) {
		return;
	}
	PanicRecord& r = *reinterpret_cast<PanicRecord*>(va);
	const Found found = core::debug::panic_check(r);
	if (found == Found::Good) {
		console::printf("previous boot panicked: %s core %u at %llu ns pc=0x%016llx "
		                "scause=0x%llx stval=0x%016llx\n",
		                core::debug::panic_reason_name(PanicReason(r.reason)), r.core,
		                ull(r.time_ns), ull(r.trap.pc), ull(r.trap.scause), ull(r.trap.stval));
		// Marked, so that no reader takes the last boot's lines for this one's.
		for (u32 at = 0; at < r.length;) {
			u32 n = 0;
			while (at + n < r.length && n < 200 && r.text[at + n] != '\n') {
				n++;
			}
			console::printf("| ");
			console::write(&r.text[at], n);
			console::printf("\n");
			at += n + (at + n < r.length && r.text[at + n] == '\n' ? 1 : 0);
		}
	} else if (found == Found::Corrupt) {
		console::printf("panic record corrupt, cleared\n");
	}
	if (found != Found::None) {
		r.magic = 0;
		to_memory(r);
	}
	report.add(boot::ReportKind::PanicRecord, boot::Severity::Info, 0, pa, u64(found),
	           "panic record %llx", ull(pa));
	g_record = &r;
#if KAOS_DEBUG
	g_found = found;
#endif
}

#if KAOS_DEBUG
void panic_selftest(const boot::BootFacts& f)
{
	char v[8] = "";
	if (!test_option(f, "kaos.test.panic=", v, sizeof(v)) || g_found != Found::None) {
		return;
	}
	g_spoil = test_option(f, "kaos.test.spoil=", v, sizeof(v));
	*reinterpret_cast<volatile u64*>(layout::KVA_EARLY) = 0; // unmapped since step 8
}
#endif

} // namespace kaos::crucible
