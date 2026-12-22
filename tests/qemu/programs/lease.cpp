// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Leases, windows and lines on real devices (LLD-02.6 §8.3): the clock chip's alarm through a
// window and a line of this program's own, the UART taken from the kernel and given back, and the
// three ways a lease ends.
#include "p1.hpp"

#include <initializer_list>
#include <kaos/abi/hw.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>

using namespace p1;

const char* const p1::kProgram = "lease";

namespace {

// QEMU's virt machine.
constexpr u64 kPlic = 0x0C00'0000, kRam = 0x8000'0000, kRtc = 0x10'1000, kUart = 0x1000'0000,
              kVirtio = 0x1000'1000;
constexpr u32 kRtcLine = 11, kUartLine = 10;
constexpr u32 kVirtioMagic = 0x7472'6976;
constexpr u32 kAlarms = 200, kWindows = 150;
constexpr u64 kMs = 1'000'000;

kaos_sysret op(u64 what, u64 h = 0, u64 a2 = 0, u64 a3 = 0, u64 a4 = 0)
{
	return call(KAOS_SYS_LEASE, what, h, a2, a3, a4);
}
kaos_handle_t made(const kaos_sysret& r, const char* what)
{
	if (r.status != KAOS_OK) {
		give_up(what);
	}
	return r.r1;
}
void is(const kaos_sysret& r, u64 want, const char* what)
{
	check(r.status == want, what);
}
kaos_handle_t root()
{
	return made(op(KAOS_LEASE_OP_ROOT), "a root lease");
}
u64 window(kaos_handle_t lease, u64 pa, u64 pages)
{
	const kaos_handle_t w = made(op(KAOS_LEASE_OP_WINDOW, lease, pa, pages), "a window");
	const u64 va = map(w, 0, pages, kReadWrite);
	if (va == 0) {
		give_up("a window cannot be mapped");
	}
	close(w); // its mapping keeps it
	return va;
}

// A set with one source.
struct Watch {
	kaos_handle_t set;
	Watch(kaos_handle_t source, u64 bits) : set(made(call(KAOS_SYS_WAITSET_CREATE), "a wait set"))
	{
		is(call(KAOS_SYS_WAITSET_WATCH, set, source, bits, 1), KAOS_OK, "a watch");
	}
	Watch(const Watch&) = delete;
	Watch& operator=(const Watch&) = delete;
	~Watch() { close(set); }
	// The next event's bits, 0 if there is none within `ns` (0: none now).
	u64 next(u64 ns, u64* stamp = nullptr) const
	{
		kaos_wait_event e{};
		const kaos_sysret r = call(KAOS_SYS_WAITSET_WAIT, set, reinterpret_cast<u64>(&e), 1,
		                           ns == 0 ? 1 : now_ns() + ns);
		if (stamp != nullptr) {
			*stamp = e.timestamp_ns;
		}
		return r.status == KAOS_OK ? e.bits : 0;
	}
	static u64 now_ns() { return now() * (1'000'000'000 / g_support->timebase_hz); }
};

u32 load(u64 va)
{
	const u32 v = *reinterpret_cast<const volatile u32*>(va);
	asm volatile("fence i, iorw" : : : "memory");
	return v;
}
void store(u64 va, u32 v)
{
	asm volatile("fence iorw, o" : : : "memory");
	*reinterpret_cast<volatile u32*>(va) = v;
	asm volatile("fence o, iorw" : : : "memory");
}
u8 load8(u64 va)
{
	const u8 v = *reinterpret_cast<const volatile u8*>(va);
	asm volatile("fence i, iorw" : : : "memory");
	return v;
}
void store8(u64 va, u8 v)
{
	asm volatile("fence iorw, o" : : : "memory");
	*reinterpret_cast<volatile u8*>(va) = v;
}

// The goldfish clock: its time in ns, and one alarm, whose line is up from then until it is told.
struct Rtc {
	u64 va;
	u64 time() const
	{
		const u32 low = load(va); // latches the high half
		return u64{load(va + 4)} << 32 | low;
	}
	void alarm(u64 at) const
	{
		store(va + 0x10, 1);
		store(va + 0x0C, u32(at >> 32));
		store(va + 0x08, u32(at)); // arms it
	}
	void quiet() const { store(va + 0x1C, 1); }
};

void refusals()
{
	const kaos_handle_t l = root();
	is(op(KAOS_LEASE_OP_WINDOW, l, kPlic, 1), KAOS_NO_RIGHTS, "the PLIC's page");
	is(op(KAOS_LEASE_OP_WINDOW, l, kRam + (2u << 20), 1), KAOS_NO_RIGHTS, "the kernel's image");
	is(op(KAOS_LEASE_OP_WINDOW, l, kRam + (32u << 20), 1), KAOS_NO_RIGHTS, "a page of RAM");
	is(op(KAOS_LEASE_OP_WINDOW, l, kRtc, 1, KAOS_LEASE_WINDOW_WC), KAOS_UNSUPPORTED, "WC");
	is(op(KAOS_LEASE_OP_LINE, l, 5000), KAOS_INVALID, "a source that is none");
	kaos_platform_fb fb{};
	fb.phys = 1;
	is(op(KAOS_LEASE_OP_PLATFORM, l, reinterpret_cast<u64>(&fb)), KAOS_OK, "PLATFORM");
	check(fb.phys == 0, "a framebuffer that is not there");
	const u64 virtio = window(l, kVirtio, 8);
	for (u32 i = 0; i < 8; i++) {
		check(load(virtio + i * kPage) == kVirtioMagic, "a virtio transport's magic");
	}
	unmap(virtio, 8);
	close(l);
}

// Alarms one after another, each told of once, at a time that fits.
u32 alarms()
{
	const kaos_handle_t l = root();
	const Rtc rtc{window(l, kRtc, 1)};
	const kaos_handle_t line = made(op(KAOS_LEASE_OP_LINE, l, kRtcLine), "the clock's line");
	is(op(KAOS_LEASE_OP_LINE, l, kRtcLine), KAOS_BUSY, "a second line of one source");
	const Watch w(line, KAOS_WS_FIRED);
	u32 fired = 0;
	for (u32 i = 0; i < kAlarms; i++) {
		const u64 before = Watch::now_ns();
		rtc.alarm(rtc.time() + 50'000);
		u64 stamp = 0;
		if (w.next(1000 * kMs, &stamp) != KAOS_WS_FIRED) {
			break;
		}
		fired++;
		check(stamp >= before && stamp <= Watch::now_ns(), "an interrupt's time");
		if (i == 0) {
			check(w.next(5 * kMs) == 0, "it fired again before its ACK");
			// QEMU's PLIC looks at a line only when its device sets it: this has the clock do so.
			store(rtc.va + 0x10, 1);
			check(w.next(5 * kMs) == 0, "a masked line fired");
			is(op(KAOS_LEASE_OP_ACK, line), KAOS_OK, "an ACK with the line still up");
			check(w.next(1000 * kMs) == KAOS_WS_FIRED, "what a masked line held is lost");
		}
		rtc.quiet();
		is(op(KAOS_LEASE_OP_ACK, line), KAOS_OK, "an ACK");
	}
	const kaos_sysret i = op(KAOS_LEASE_OP_INFO, line);
	check(i.status == KAOS_OK && i.r2 == fired + 1 && i.r3 == kRtcLine, "INFO");
	is(op(KAOS_LEASE_OP_DESTROY_DERIVED, l, line), KAOS_OK, "DESTROY_DERIVED");
	is(op(KAOS_LEASE_OP_ACK, line), KAOS_REVOKED, "an ACK of what is gone");
	close(l);
	return fired;
}

// HLD-01 §4.11: this program drives the UART; the kernel's lines go to the log only.
void console()
{
	const kaos_handle_t l = root();
	const u64 uart = window(l, kUart, 1);
	Line() << "lease: this line is in the log only";
	const kaos_handle_t line = made(op(KAOS_LEASE_OP_LINE, l, kUartLine), "the UART's line");
	const Watch w(line, KAOS_WS_FIRED), clear(l, KAOS_WS_CLEAR);
	u32 fired = 0;
	for (const char* s = "lease: the driver has the UART\r\n"; *s != 0; s++) {
		store8(uart, u8(*s));
		store8(uart + 1, 2); // tell me when it is out
		fired += w.next(1000 * kMs) == KAOS_WS_FIRED;
		(void)load8(uart + 2); // why, which also takes it back
		store8(uart + 1, 0);
		is(op(KAOS_LEASE_OP_ACK, line), KAOS_OK, "the UART's ACK");
	}
	store8(uart + 1, 2); // left on, as a driver that crashed would
	is(op(KAOS_LEASE_OP_DONE, l), KAOS_OK, "DONE");
	check(clear.next(1000 * kMs) == KAOS_WS_CLEAR, "a lease that is DONE is not clear");
	Line() << "lease: the kernel has it back, " << fired << " interrupts";
	unmap(uart, 1);
	close(l);
}

// §4.3: END asks, DONE answers; or nobody does, and the deadline ends it.
void ends()
{
	for (const bool answered : {true, false}) {
		const kaos_handle_t l = root();
		const u64 rtc = window(l, kRtc, 1);
		const kaos_handle_t line = made(op(KAOS_LEASE_OP_LINE, l, kRtcLine), "a line");
		const Watch w(l, u64{KAOS_WS_QUIESCING} | KAOS_WS_CLEAR);
		check(survives(try_load, rtc), "a load from a window");
		const u64 t0 = Watch::now_ns();
		is(op(KAOS_LEASE_OP_END, l), KAOS_BUSY, "END");
		check(op(KAOS_LEASE_OP_STATE, l).r1 == KAOS_LEASE_QUIESCING, "it is not quiescing");
		check(w.next(0) == KAOS_WS_QUIESCING, "nobody was asked");
		check(load(rtc) != 0 || load(rtc + 4) != 0, "a quiescing lease's window");
		if (answered) {
			is(op(KAOS_LEASE_OP_DONE, l), KAOS_OK, "DONE");
		}
		check(w.next(1000 * kMs) == KAOS_WS_CLEAR, "it is not clear");
		const u64 took = Watch::now_ns() - t0;
		check(answered ? took < 40 * kMs : took >= 50 * kMs && took < 200 * kMs,
		      "the time a lease took to end");
		check(op(KAOS_LEASE_OP_STATE, l).r1 == KAOS_LEASE_CLEAR, "STATE");
		is(op(KAOS_LEASE_OP_INFO, line), KAOS_REVOKED, "its line");
		check(!survives(try_load, rtc), "a load after the end of the lease");
		is(op(KAOS_LEASE_OP_WINDOW, l, kRtc, 1), KAOS_REVOKED, "a window of a clear lease");
		unmap(rtc, 1);
		close(line);
		close(l);
	}
}

// More than a step's worth, gone at once.
void many()
{
	const kaos_handle_t l = root();
	static u64 va[kWindows];
	for (u64& at : va) {
		at = window(l, kRtc, 1);
	}
	const Watch w(l, KAOS_WS_CLEAR);
	is(op(KAOS_LEASE_OP_END, l, KAOS_LEASE_END_GONE), KAOS_OK, "END of what is gone");
	check(w.next(1000 * kMs) == KAOS_WS_CLEAR, "many windows are not gone");
	check(!survives(try_load, va[0]) && !survives(try_load, va[kWindows - 1]),
	      "a load from one of many");
	for (const u64 at : va) {
		unmap(at, 1);
	}
	close(l);
}

} // namespace

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64)
{
	g_start = start;
	g_support = support;
	refusals();
	const u32 fired = alarms();
	console();
	ends();
	many();
	const u64 frames = frames_used();
	many();
	check(frames_used() == frames, "frames are left behind");
	Line() << "lease: alarms=" << fired << " selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	exit(g_bad);
}
