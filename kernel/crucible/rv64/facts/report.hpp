// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The platform report (LLD-01.6 §3.4, §4.14): four pages, a header and up to 255 entries,
// appended in the order facts are found and frozen when init starts. The kernel keeps one in
// .bss; host tests make their own.
#pragma once

#include "facts.hpp"

#include <kaos/abi/report.h>

namespace kaos::boot {

enum class ReportKind : u16 {
	VmMode = KAOS_REPORT_VM_MODE,
	Ram = KAOS_REPORT_RAM,
	RamDropped = KAOS_REPORT_RAM_DROPPED,
	ReservedIgnored = KAOS_REPORT_RESERVED_IGNORED,
	Hart = KAOS_REPORT_HART,
	HartExcluded = KAOS_REPORT_HART_EXCLUDED,
	HartOverLimit = KAOS_REPORT_HART_OVER_LIMIT,
	ExtAbsent = KAOS_REPORT_EXT_ABSENT,
	ExtProbed = KAOS_REPORT_EXT_PROBED,
	ExtAssumed = KAOS_REPORT_EXT_ASSUMED,
	CboBlock = KAOS_REPORT_CBO_BLOCK,
	Vlenb = KAOS_REPORT_VLENB,
	AsidBits = KAOS_REPORT_ASID_BITS,
	Intc = KAOS_REPORT_INTC,
	IntcRejected = KAOS_REPORT_INTC_REJECTED,
	Timer = KAOS_REPORT_TIMER,
	Sbi = KAOS_REPORT_SBI,
	SbiExtAbsent = KAOS_REPORT_SBI_EXT_ABSENT,
	Iommu = KAOS_REPORT_IOMMU,
	Entropy = KAOS_REPORT_ENTROPY,
	Console = KAOS_REPORT_CONSOLE,
	CmdlineTruncated = KAOS_REPORT_CMDLINE_TRUNCATED,
	Initrd = KAOS_REPORT_INITRD,
	Lottery = KAOS_REPORT_LOTTERY,
	HartStartFailed = KAOS_REPORT_HART_START_FAILED,
	PanicRecord = KAOS_REPORT_PANIC_RECORD,
	IrqTypeConflict = KAOS_REPORT_IRQ_TYPE_CONFLICT,
	IrqSpecsDropped = KAOS_REPORT_IRQ_SPECS_DROPPED,
	PropIgnored = KAOS_REPORT_PROP_IGNORED,
	Arena = KAOS_REPORT_ARENA,
	Objects = KAOS_REPORT_OBJECTS,
	OptionIgnored = KAOS_REPORT_OPTION_IGNORED,
	Truncated = KAOS_REPORT_TRUNCATED,
};
enum class Severity : u8 { Info = 0, Degraded = 1, Unsupported = 2, Error = 3 };
const char* report_kind_name(u16 kind);

// Where console lines go: called once per whole line, without the newline.
using LineSink = void (*)(const char* line, u32 len, void* ctx);

struct alignas(4096) ReportPages {
	kaos_report_header header;
	kaos_report_entry entries[KAOS_REPORT_MAX_ENTRIES];
};
static_assert(sizeof(ReportPages) == std::size_t{KAOS_REPORT_PAGES} * 4096);

class Report
{
  public:
	// Formats `text` with a bounded printf subset: %s %c %d %u %x %ld %lu %lx %lld %llu %llx %%,
	// and a zero-padded width on u and x (%016llx).
	[[gnu::format(printf, 7, 8)]]
	void add(ReportKind kind, Severity sev, u32 subject, u64 a, u64 b, const char* fmt, ...);

	// Completes the header; no entry is added afterwards (add() then does nothing).
	struct Freeze {
		u64 boot_ns;
		u8 vm_mode, intc, credited_entropy;
		u32 cores_started, harts_seen;
	};
	void freeze(const Freeze& f);
	bool frozen() const { return frozen_; }

	u32 count() const { return count_; }
	const kaos_report_entry& entry(u32 i) const { return pages_.entries[i]; }
	const ReportPages& pages() const { return pages_; }

	// The console summary (§3.4): the `platform:` line (built by the caller from the Info facts
	// it knows), then one line per entry of severity Degraded or worse.
	void summary(LineSink sink, void* ctx) const;

  private:
	ReportPages pages_{};
	u32 count_ = 0;
	bool frozen_ = false;
};

// The entries the facts alone give (§3.4), in the order the kernel finds them: RAM, harts,
// extensions absent on core 0, block sizes, the interrupt controller, the console, the command
// line, the initrd, the IOMMU line. Called after the probes (LLD-01.1 §4.6 step 11).
void report_facts(const BootFacts& f, Report& r);

// A bounded formatter for kernel text: writes at most `cap - 1` chars and a NUL.
[[gnu::format(printf, 3, 4)]]
u32 format(char* out, u32 cap, const char* fmt, ...);
u32 vformat(char* out, u32 cap, const char* fmt, __builtin_va_list ap);

} // namespace kaos::boot
