// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel's console: see console.hpp.
#include "console.hpp"

#include "boot.hpp"
#include "kmem.hpp"
#include "kworld.hpp"
#include "sbi.hpp"
#include "sbi_early.hpp"
#include "sv/space.hpp"
#include "time.hpp"

#include <debug/log_ring.hpp>

namespace kaos::crucible::console {

namespace {

bool probe(u64 eid)
{
	return sbi_call(EID_BASE, 3, eid).value != 0;
}

constinit SbiFacts g_sbi{};
constinit Sink g_sink = Sink::Legacy;
constinit uptr g_uart = 0;
constinit u8 g_shift = 0, g_width = 1;
constinit u32 g_lock = 0;
constinit u32 g_yielded = 0, g_lcr = 0; // under it: leases that have the UART, and its format
// The system log (LLD-02.7 §4.10), under the console lock. What is written before its pages exist
// waits in the image.
constinit core::debug::LogRing<KernelWorld> g_log{};
constinit char g_early_log[1024];
constinit u32 g_early_used = 0;
// DBCN takes a physical address: lines are copied here (in the image, whose PA is fixed).
alignas(64) constinit char g_dbcn_buf[256];

constexpr u32 UART_THR = 0, UART_IER = 1, UART_LCR = 3, UART_LSR = 5, IER_THRI = 1u << 1,
              LSR_THRE = 1u << 5, LSR_TEMT = 1u << 6;

u32 uart_reg(u32 r)
{
	const uptr a = g_uart + (uptr(r) << g_shift);
	return g_width == 4 ? *reinterpret_cast<volatile u32*>(a) : *reinterpret_cast<volatile u8*>(a);
}
void uart_put(u32 r, u32 v)
{
	const uptr a = g_uart + (uptr(r) << g_shift);
	if (g_width == 4) {
		*reinterpret_cast<volatile u32*>(a) = v;
	} else {
		*reinterpret_cast<volatile u8*>(a) = u8(v);
	}
}
void uart_putc(char c)
{
	for (u32 spin = 0; !(uart_reg(UART_LSR) & LSR_THRE) && spin < (1u << 20); spin++) {
	}
	uart_put(UART_THR, u8(c));
}

void uart_write(const char* s, u32 n)
{
	for (u32 i = 0; i < n; i++) {
		if (s[i] == '\n') {
			uart_putc('\r');
		}
		uart_putc(s[i]);
	}
}
void legacy_write(const char* s, u32 n)
{
	for (u32 i = 0; i < n; i++) {
		sbi_early::putc(s[i]);
	}
}

void dbcn_write(const char* s, u32 n)
{
	const u64 pa_base = reinterpret_cast<u64>(g_dbcn_buf) - g_early_result.offset;
	while (n) {
		u32 k = n;
		if (k > sizeof g_dbcn_buf) {
			k = u32(sizeof g_dbcn_buf);
		}
		for (u32 i = 0; i < k; i++) {
			g_dbcn_buf[i] = s[i]; // OpenSBI writes CR before LF itself
		}
		const u32 consumed = k;
		u32 done = 0;
		while (done < k) {
			const SbiRet r = sbi_call(EID_DBCN, 0, k - done, pa_base + done, 0);
			if (r.error != 0) { // fall back for good
				g_sink = Sink::Legacy;
				for (u32 i = done; i < k; i++) {
					sbi_early::putc(g_dbcn_buf[i]);
				}
				break;
			}
			done += u32(r.value);
		}
		s += consumed;
		n -= consumed;
	}
}

void lock()
{
	while (__atomic_exchange_n(&g_lock, 1, __ATOMIC_ACQUIRE)) {
	}
}
void unlock()
{
	__atomic_store_n(&g_lock, 0, __ATOMIC_RELEASE);
}

void log_append(const char* s, u32 n)
{
	if (g_log) {
		g_log.append(u32(this_core().index), core_clock().now(), s, n);
		return;
	}
	for (u32 i = 0; i < n && g_early_used < sizeof(g_early_log); i++) {
		g_early_log[g_early_used++] = s[i];
	}
}

void to_sink(const char* s, u32 n)
{
	switch (g_sink) {
	case Sink::None:
		return;
	case Sink::Uart:
		uart_write(s, n);
		return;
	case Sink::Dbcn:
		dbcn_write(s, n);
		return;
	case Sink::Legacy:
		legacy_write(s, n);
		return;
	}
}

void write_locked(const char* s, u32 n)
{
	log_append(s, n);
	if (g_yielded == 0) {
		to_sink(s, n);
		if (g_log) {
			g_log.on_console();
		}
	}
}

} // namespace

const SbiFacts& sbi()
{
	return g_sbi;
}
Sink sink()
{
	return g_sink;
}
uptr uart_va()
{
	return g_uart;
}
void uart_thre_irq(bool on)
{
	for (u32 spin = 0; !(uart_reg(UART_LSR) & LSR_THRE) && spin < (1u << 20); spin++) {
	}
	uart_put(UART_IER, on ? IER_THRI : 0);
}

const char* sink_name(Sink s)
{
	switch (s) {
	case Sink::Legacy:
		return "sbi-legacy";
	case Sink::Dbcn:
		return "sbi-dbcn";
	case Sink::Uart:
		return "uart";
	case Sink::None:
		return "none";
	}
	return "?";
}

void early_init()
{
	const SbiRet v = sbi_call(EID_BASE, 0);
	g_sbi.spec_major = u32(u64(v.value) >> 24) & 0x7f;
	g_sbi.spec_minor = u32(v.value) & 0xffffff;
	g_sbi.impl_id = u64(sbi_call(EID_BASE, 1).value);
	g_sbi.impl_version = u64(sbi_call(EID_BASE, 2).value);
	g_sbi.hsm = probe(EID_HSM);
	g_sbi.time = probe(EID_TIME);
	g_sbi.ipi = probe(EID_IPI);
	g_sbi.rfence = probe(EID_RFENCE);
	g_sbi.srst = probe(EID_SRST);
	g_sbi.dbcn = probe(EID_DBCN);
	g_sink = g_sbi.dbcn ? Sink::Dbcn : Sink::Legacy;
}

void kernel_init(const boot::BootFacts& f, bool svpbmt)
{
	if (f.opt.console == boot::ConsoleChoice::None) {
		g_sink = Sink::None;
		return;
	}
	if (f.console.kind != boot::ConsoleKind::Ns16550) {
		return; // SBI stays (chosen, or no UART)
	}
	const u64 page = f.console.base & ~(PAGE_SIZE - 1);
	const u64 span =
	    ((f.console.base + (f.console.size ? f.console.size : PAGE_SIZE) + PAGE_SIZE - 1) &
		 ~(PAGE_SIZE - 1)) -
	    page;
	const u64 perm = PTE_KERN_RW | (svpbmt ? sv::PBMT_IO << sv::PTE_PBMT_SHIFT : 0);
	const uptr va = kmap_device(page, span, perm);
	if (va == 0) {
		return; // no table: the SBI console stays
	}
	lock();
	g_shift = f.console.reg_shift;
	g_width = f.console.io_width == 4 ? 4 : 1;
	g_uart = va + (f.console.base - page);
	g_sink = Sink::Uart;
	unlock();
}

void write(const char* s, u32 n)
{
	lock();
	write_locked(s, n);
	unlock();
}

void drain()
{
	lock();
	for (u32 i = 0; g_sink == Sink::Uart && g_yielded == 0 && i < (1u << 20) &&
	                !(uart_reg(UART_LSR) & LSR_TEMT);
	     i++) {
	}
	unlock();
}

void yield()
{
	lock();
	if (g_yielded++ == 0 && g_uart != 0) {
		g_lcr = uart_reg(UART_LCR);
	}
	unlock();
}
void resume()
{
	lock();
	if (--g_yielded == 0 && g_uart != 0) {
		uart_put(UART_LCR, g_lcr); // first: it chooses what the next register is
		uart_put(UART_IER, 0);
	}
	if (g_yielded == 0) {
		to_sink("\n", 1); // whatever it was in the middle of
		constexpr char kLine[] = "-- console: driver ended --\n";
		write_locked(kLine, sizeof kLine - 1);
	}
	unlock();
}

constinit const kaos_log_header* g_log_pages = nullptr;

void log_init(void* pages)
{
	lock();
	g_log_pages = static_cast<const kaos_log_header*>(pages);
	g_log = core::debug::LogRing<KernelWorld>(pages);
	log_append(g_early_log, g_early_used);
	g_log.on_console();
	unlock();
}

void panic_write(const char* s, u32 n)
{
	log_append(s, n);
	if (g_sbi.dbcn) {
		dbcn_write(s, n);
	} else if (g_uart != 0) {
		uart_write(s, n);
	} else {
		legacy_write(s, n);
	}
}

u32 log_tail(char* out, u32 cap)
{
	return g_log ? g_log.tail(out, cap) : 0;
}

void puthex(u64 v)
{
	printf("0x%016llx", static_cast<unsigned long long>(v));
}

void puts(const char* s)
{
	u32 n = 0;
	while (s[n]) {
		n++;
	}
	write(s, n);
}

void printf(const char* fmt, ...)
{
	char buf[512];
	__builtin_va_list ap;
	__builtin_va_start(ap, fmt);
	const u32 n = boot::vformat(buf, sizeof buf, fmt, ap);
	__builtin_va_end(ap);
	write(buf, n);
}

void line_sink(const char* line, u32 len, void*)
{
	lock();
	write_locked(line, len);
	write_locked("\n", 1);
	unlock();
}

void report_boot(boot::Report& r, u32 lottery)
{
	using boot::ReportKind;
	using boot::Severity;
	r.add(ReportKind::Sbi, Severity::Info, 0, (u64(g_sbi.spec_major) << 24) | g_sbi.spec_minor,
	      g_sbi.impl_id, "SBI %u.%u impl %llu", g_sbi.spec_major, g_sbi.spec_minor,
	      static_cast<unsigned long long>(g_sbi.impl_id));
	const struct {
		bool have;
		u64 eid;
		const char* name;
	} exts[] = {{g_sbi.hsm, EID_HSM, "HSM"},    {g_sbi.time, EID_TIME, "TIME"},
	            {g_sbi.ipi, EID_IPI, "IPI"},    {g_sbi.rfence, EID_RFENCE, "RFENCE"},
	            {g_sbi.srst, EID_SRST, "SRST"}, {g_sbi.dbcn, EID_DBCN, "DBCN"}};
	for (const auto& e : exts) {
		if (!e.have) {
			r.add(ReportKind::SbiExtAbsent, Severity::Degraded, u32(e.eid), 0, 0, "no SBI %s",
			      e.name);
		}
	}
	if (lottery > 1) {
		r.add(ReportKind::Lottery, Severity::Degraded, 0, lottery, 0, "%u harts entered _start",
		      lottery);
	}
}

} // namespace kaos::crucible::console
