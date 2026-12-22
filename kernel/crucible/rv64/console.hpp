// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel's console (HLD-01 §4.11; LLD-01.1 §4.6 steps 1 and 10): SBI DBCN when the firmware
// has it, else the legacy console_putchar, until step 10 moves the console to the stdout-path
// UART mapped in KVA_DEVICE. Whole lines go out under the console lock, and every byte also into
// the system log (LLD-02.7 §4.10), whatever the console is. A panic takes no lock.
#pragma once

#include "facts/facts.hpp"
#include "facts/report.hpp"
#include "layout.hpp"

#include <kaos/abi/ring.h>

namespace kaos::crucible::console {

enum class Sink : u8 { Legacy, Dbcn, Uart, None };

// The SBI base extension (LLD-01.6 §3.4 entries SBI and SBI_EXT_ABSENT).
struct SbiFacts {
	u32 spec_major, spec_minor;
	u64 impl_id, impl_version;
	bool hsm, time, ipi, rfence, srst, dbcn;
};
const SbiFacts& sbi();

// Step 1: probe SBI, choose DBCN or the legacy console.
void early_init();
// Step 10: the UART from the facts, unless the command line chose SBI or none; maps its
// registers in KVA_DEVICE.
void kernel_init(const boot::BootFacts& f, bool svpbmt);
Sink sink();
const char* sink_name(Sink s);
uptr uart_va();
// The UART's transmit-empty interrupt, for intc_selftest: nothing may print while it is on.
void uart_thre_irq(bool on);

void write(const char* s, u32 n);
void puts(const char* s);
void drain(); // until the UART has sent the last of it: before a reset
void puthex(u64 v);
[[gnu::format(printf, 1, 2)]] void printf(const char* fmt, ...);
// HLD-01 §4.11: a program has a window on the UART. From yield's return the kernel writes to the
// log only, the firmware's console included, until as many calls of resume.
void yield();
void resume();
// The system log's KAOS_LOG_PAGES zeroed pages, once they exist: what was written so far goes in.
void log_init(void* pages);
extern const kaos_log_header* g_log_pages; // null until then: for a debugger (tools/lldb/kaos.py)
// A panic's: to SBI DBCN if there is one, else to the UART itself (HLD-01 §4.11's last row), and to
// the log. No lock: every other core has stopped.
void panic_write(const char* s, u32 n);
u32 log_tail(char* out, u32 cap); // the log's end, whole records; its length

// A Report::summary sink: one line, plus the newline.
void line_sink(const char* line, u32 len, void* ctx);

// The SBI facts as report entries (SBI, SBI_EXT_ABSENT), and LOTTERY when several harts entered.
void report_boot(boot::Report& r, u32 lottery);

} // namespace kaos::crucible::console
