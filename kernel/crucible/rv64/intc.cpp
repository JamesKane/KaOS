// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The PLIC (LLD-01.4 §2.1, §4.2), SBI IPIs (§4.6) and their self-test: see intc.hpp.
#include "intc.hpp"

#include "boot.hpp"
#include "console.hpp"
#include "facts/facts.hpp"
#include "harts.hpp"
#include "kmem.hpp"
#include "kspace.hpp"
#include "ktest_kernel.hpp"
#include "kthreads.hpp"
#include "kworld.hpp"
#include "sbi.hpp"
#include "sv/space.hpp"
#include "time.hpp"

#include <crucible/barrier.hpp>
#include <hw/lease.hpp>

namespace kaos::crucible {
namespace {

using ull = unsigned long long;
using core::intc::CoreIntc;
using core::intc::LineSlot;

constexpr u32 PLIC_MAX_SOURCES = 1023;
constexpr u64 PLIC_ENABLES = 0x2000, PLIC_ENABLE_STRIDE = 0x80;
constexpr u64 PLIC_CONTEXTS = 0x200000, PLIC_CONTEXT_STRIDE = 0x1000, PLIC_CLAIM = 4;
constexpr u32 PLIC_PRIO_MASKED = 0, PLIC_PRIO_ON = 1, PLIC_THRESHOLD_OPEN = 0;

struct Plic {
	uptr prio, enable, context; // the three windows' KVAs; 0: no PLIC
};
constinit Plic g_plic{};
constinit LineSlot g_lines[PLIC_MAX_SOURCES + 1]{};
constinit u64 g_line_table_lock = 0;
constinit bool g_ipi_ready = false;
constinit u64 g_stopped = 0; // cores that have obeyed a Stop

#if KAOS_DEBUG
constinit bool g_flaw_no_mask = false; // intc_selftest's control
constinit void (*g_kick_test)() = nullptr;
constinit void (*g_line_test)(LineSlot&, u64) = nullptr;
#endif

volatile u32* reg32(uptr at)
{
	return reinterpret_cast<volatile u32*>(at);
}
uptr enable_word(u32 ctx, u32 s)
{
	return g_plic.enable + PLIC_ENABLE_STRIDE * ctx + 4 * u64(s / 32);
}
uptr claim_reg(u32 ctx)
{
	return g_plic.context + PLIC_CONTEXT_STRIDE * ctx + PLIC_CLAIM;
}

// The SBI call's error, 0 if every core in `cores` was signalled. Hart ids are sparse: one call
// for each run of ids that fits a 64-bit mask.
long sbi_ipi(u64 cores)
{
	while (cores != 0) {
		u64 base = ~u64{0};
		for (u64 m = cores; m != 0; m &= m - 1) {
			const u64 h = core_record(u32(__builtin_ctzll(m))).hartid;
			base = h < base ? h : base;
		}
		u64 mask = 0, rest = 0;
		for (u64 m = cores; m != 0; m &= m - 1) {
			const u64 h = core_record(u32(__builtin_ctzll(m))).hartid;
			if (h - base < 64) {
				mask |= u64(1) << (h - base);
			} else {
				rest |= m & -m;
			}
		}
		if (const SbiRet r = sbi_call(EID_IPI, 0, mask, base); r.error != 0) {
			return r.error;
		}
		cores = rest;
	}
	return 0;
}

struct KernelIntcPlatform {
	using W = KernelWorld;
	CoreIntc& intc(u32 core)
	{
		static_assert(sizeof(CoreIntc) <= sizeof(Core::intc_));
		return *reinterpret_cast<CoreIntc*>(core_record(core).intc_);
	}
	u32 self() { return u32(this_core().index); }
	u64 started() { return started_cores(); }
	u64 now_ns() { return core_clock().now(); }
	void lock() { KernelWorld::lock(&g_line_table_lock); }
	void unlock() { KernelWorld::unlock(&g_line_table_lock); }

	u32 claim() { return mmio::read32(reg32(claim_reg(intc(self()).plic_ctx))); }
	void line_complete(u32 s) { mmio::write32_relaxed(reg32(claim_reg(intc(self()).plic_ctx)), s); }
	// The priority, not the enable bit: one store, no lock, and the gateway holds what arrives.
	void line_mask(u32 s)
	{
#if KAOS_DEBUG
		if (g_flaw_no_mask) {
			return;
		}
#endif
		mmio::write32_relaxed(reg32(g_plic.prio + 4 * u64(s)), PLIC_PRIO_MASKED);
	}
	void line_unmask(u32 s) { mmio::write32(reg32(g_plic.prio + 4 * u64(s)), PLIC_PRIO_ON); }
	// Under the line table lock: the enable word is shared by 32 sources. The complete after the
	// enable frees a claim whose own complete an unroute cut off (the PLIC ignores a complete from
	// a context where the source is not enabled); with nothing in flight it does nothing.
	void line_route(u32 s, u32 core)
	{
		const u32 ctx = intc(core).plic_ctx;
		volatile u32* w = reg32(enable_word(ctx, s));
		mmio::write32(w, mmio::read32(w) | 1u << (s % 32));
		mmio::write32(reg32(claim_reg(ctx)), s);
	}
	void line_unroute(u32 s, u32 core)
	{
		volatile u32* w = reg32(enable_word(intc(core).plic_ctx, s));
		mmio::write32(w, mmio::read32(w) & ~(1u << (s % 32)));
	}
	[[noreturn]] void bad_source(u32 s) { kpanic("the PLIC claimed an unknown source", s); }
	void line_fired(LineSlot& l, u64 stamp)
	{
#if KAOS_DEBUG
		if (g_line_test != nullptr) {
			g_line_test(l, stamp);
			return;
		}
#endif
		core::hw::Hw<KernelPlatform>::line_fired(l, stamp);
	}

	void raise_ipi(u64 cores)
	{
		full_fence(); // the kinds words before firmware's write
		if (const long e = sbi_ipi(cores); e != 0) {
			kpanic("SBI send_ipi failed", u64(e)); // a lost shootdown cannot be recovered
		}
	}
	void clear_ipi()
	{
		asm volatile("csrc sip, %0" : : "r"(SIP_SSIP) : "memory");
		io_full_fence(); // the clear before the word is read
	}
	void answer_remote() { g_tlb.answer_remote(); }
	void note_kick()
	{
		KernelSched::on_kick(self());
#if KAOS_DEBUG
		if (g_kick_test != nullptr) {
			g_kick_test();
		}
#endif
	}
	[[noreturn]] void stop_core() { stop_this_core(); }
};

constinit KernelIntcPlatform g_platform{};
constinit core::intc::Intc<KernelIntcPlatform> g_intc{g_platform, g_lines};

uptr map_window(u64 pa, u64 len, u64 perm)
{
	const u64 page = pa & ~(PAGE_SIZE - 1);
	const uptr va = kmap_device(page, (pa + len - page + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1), perm);
	if (va == 0) {
		kpanic("the PLIC cannot be mapped", pa);
	}
	return va + (pa - page);
}

} // namespace

void intc_init(const boot::BootFacts& f, bool svpbmt)
{
	const boot::IntcFacts& in = f.intc;
	if (in.kind != boot::IntcKind::Plic) {
		return;
	}
	if (in.plic_ndev == 0 || in.plic_ndev > PLIC_MAX_SOURCES) {
		kpanic("PLIC source count", in.plic_ndev);
	}
	u32 contexts = 0;
	for (u32 i = 0; i < f.hart_count; i++) {
		if (f.harts[i].usable && f.harts[i].plic_s_context >= contexts) {
			contexts = f.harts[i].plic_s_context + 1;
		}
	}
	const u64 perm = PTE_KERN_RW | (svpbmt ? sv::PBMT_IO << sv::PTE_PBMT_SHIFT : 0);
	g_plic.prio = map_window(in.plic_base, 4 * u64(in.plic_ndev + 1), perm);
	g_plic.enable = map_window(in.plic_base + PLIC_ENABLES, PLIC_ENABLE_STRIDE * contexts, perm);
	g_plic.context = map_window(in.plic_base + PLIC_CONTEXTS, PLIC_CONTEXT_STRIDE * contexts, perm);

	g_intc.init(in.plic_ndev);
	for (u32 i = 0; i < f.n_irq_specs; i++) {
		g_intc.set_trigger(f.irq_specs[i].source, core::intc::trigger_of(f.irq_specs[i].dt_type));
	}
	for (u32 s = 1; s <= in.plic_ndev; s++) {
		mmio::write32(reg32(g_plic.prio + 4 * u64(s)), PLIC_PRIO_MASKED);
	}
	// A claim firmware never completed would keep its source silent for good.
	const u32 ctx = f.harts[f.boot_index].plic_s_context;
	for (u32 s = 1; s <= in.plic_ndev; s++) {
		mmio::write32(reg32(enable_word(ctx, s)), 1u << (s % 32));
		mmio::write32(reg32(claim_reg(ctx)), s);
		mmio::write32(reg32(enable_word(ctx, s)), 0);
	}
}

// Here and not in intc_init: OpenSBI closes a hart's context (threshold 7) when it starts it.
void intc_init_core(const boot::BootFacts& f, u32 hart)
{
	CoreIntc& c = g_platform.intc(g_platform.self());
	c = {};
	c.plic_ctx = g_plic.prio != 0 ? f.harts[hart].plic_s_context : ~0u;
	if (g_plic.prio != 0) {
		for (u32 w = 0; w <= f.intc.plic_ndev; w += 32) {
			mmio::write32(reg32(enable_word(c.plic_ctx, w)), 0);
		}
		mmio::write32(reg32(claim_reg(c.plic_ctx) - PLIC_CLAIM), PLIC_THRESHOLD_OPEN);
	}
	asm volatile("csrs sie, %0" : : "r"(SIP_SSIP | (g_plic.prio != 0 ? SIP_SEIP : 0)));
	__atomic_store_n(&g_ipi_ready, true, __ATOMIC_RELEASE);
}

void intc_dispatch(u64 sip)
{
	if (sip & SIP_SSIP) {
		g_intc.take_ipi();
	}
	if ((sip & SIP_SEIP) && g_plic.prio != 0) {
		g_intc.take_lines();
	}
}

core::intc::Status KernelPlatform::line_bind(u32 source, u32 owner, u64 gen, u32& core)
{
	return g_intc.bind(source, owner, gen, core);
}
void KernelPlatform::line_ack(u32 source)
{
	g_intc.ack(source);
}
void KernelPlatform::line_kill(u32 source)
{
	g_intc.kill(source);
}
void KernelPlatform::line_unbind(u32 source)
{
	g_intc.unbind(source);
}

void send_ipi(u64 cores, IpiKind k)
{
	g_intc.send_ipi(cores, k);
}

void poll_stop()
{
	const u32 kinds =
	    KernelWorld::load32(&g_platform.intc(g_platform.self()).ipi_kinds, sync::Order::relaxed);
	if (kinds & core::intc::ipi_bit(IpiKind::Stop)) {
		g_platform.stop_core();
	}
}

[[noreturn]] void stop_this_core()
{
	asm volatile("csrw sie, zero");
	__atomic_fetch_or(&g_stopped, u64(1) << this_core().index, __ATOMIC_RELEASE);
	park_forever();
}

void stop_others()
{
	static constinit u32 once = 0;
	if (!__atomic_load_n(&g_ipi_ready, __ATOMIC_ACQUIRE) ||
	    __atomic_exchange_n(&once, 1, __ATOMIC_ACQ_REL) != 0) {
		return;
	}
	const u64 others = started_cores() & ~(u64(1) << this_core().index);
	for (u64 m = others; m != 0; m &= m - 1) {
		core::intc::ipi_post<KernelWorld>(&g_platform.intc(u32(__builtin_ctzll(m))).ipi_kinds,
		                                  IpiKind::Stop);
	}
	full_fence();
	(void)sbi_ipi(others); // best effort: this core is already panicking
	const u64 until = core_clock().now() + 1'000'000;
	while ((__atomic_load_n(&g_stopped, __ATOMIC_ACQUIRE) & others) != others &&
	       core_clock().now() < until) {
		cpu_relax();
	}
}

#if KAOS_DEBUG

namespace {

// ---- ipi_all_pairs ----------------------------------------------------------------------------

struct alignas(64) PingRow {
	u64 to[layout::MAX_CORES]; // by the row's core, for each other core
};
constinit PingRow g_ping[layout::MAX_CORES]{}, g_pong[layout::MAX_CORES]{};
constinit u64 g_answered[layout::MAX_CORES]{};
constinit u32 g_rounds = 100;
constinit u32 g_unanswered = 0;
constinit u32 g_finished = 0;

// A kick: answer every core whose ping has moved.
void answer_pings()
{
	const u32 me = u32(this_core().index);
	for (u64 m = started_cores(); m != 0; m &= m - 1) {
		const u32 c = u32(__builtin_ctzll(m));
		const u64 n = __atomic_load_n(&g_ping[c].to[me], __ATOMIC_ACQUIRE);
		if (n != g_pong[me].to[c]) {
			__atomic_store_n(&g_pong[me].to[c], n, __ATOMIC_RELEASE);
		}
	}
}

// Handles this core's own interrupts until `done` or `ns` have passed.
template <class F> bool serve_until(u64 ns, F done)
{
	const u64 end = core_clock().now() + ns;
	while (!done()) {
		intc_dispatch(read_sip());
		if (core_clock().now() > end) {
			return done();
		}
	}
	return true;
}

bool ping(u32 to)
{
	const u32 me = u32(this_core().index);
	const u64 n = g_ping[me].to[to] + 1;
	__atomic_store_n(&g_ping[me].to[to], n, __ATOMIC_RELEASE);
	send_ipi(u64(1) << to, IpiKind::Kick);
	return serve_until(1'000'000'000,
	                   [&] { return __atomic_load_n(&g_pong[to].to[me], __ATOMIC_ACQUIRE) == n; });
}

// Every core to every other core, all at once, so kicks from several senders merge.
void ping_all(u32 core)
{
	const u64 others = started_cores() & ~(u64(1) << core);
	for (u32 r = 0; r < g_rounds; r++) {
		for (u64 m = others; m != 0; m &= m - 1) {
			if (!ping(u32(__builtin_ctzll(m)))) {
				__atomic_fetch_add(&g_unanswered, 1, __ATOMIC_RELAXED);
				break;
			}
			g_answered[core]++;
		}
	}
	// Go on answering until every core is done.
	__atomic_fetch_add(&g_finished, 1, __ATOMIC_ACQ_REL);
	const u32 all = u32(__builtin_popcountll(started_cores()));
	(void)serve_until(10'000'000'000,
	                  [&] { return __atomic_load_n(&g_finished, __ATOMIC_ACQUIRE) == all; });
}

// ---- The UART's line --------------------------------------------------------------------------

// "Transmit holding register empty" is a level the test turns on and off with one register. No
// byte is printed while it runs.
constinit u32 g_fired = 0, g_fired_core = 0;
constinit u64 g_fired_stamp = 0;

void uart_fired(LineSlot& l, u64 stamp)
{
	if (core::intc::fire(l)) {
		g_fired_core = u32(this_core().index);
		g_fired_stamp = stamp;
		__atomic_fetch_add(&g_fired, 1, __ATOMIC_RELEASE);
	}
}

const char* line_on(u32 core, u32 source)
{
	constexpr u64 kSoon = 200'000'000, kQuiet = 1'000'000;
	const auto fired = [](u32 n) {
		return [n] { return __atomic_load_n(&g_fired, __ATOMIC_ACQUIRE) >= n; };
	};
	CoreIntc& c = g_platform.intc(core);
	const u32 claims = __atomic_load_n(&c.claims, __ATOMIC_RELAXED);
	g_fired = 0;
	u32 got = 0;
	const u64 t0 = core_clock().now();
	if (g_intc.bind(source, 1, 1, got) != core::intc::Status::ok || got != core) {
		return "the line did not go to the least-loaded core";
	}
	console::uart_thre_irq(true);
	if (!serve_until(kSoon, fired(1))) {
		return "the line never fired";
	}
	if (g_fired_core != core || g_fired_stamp < t0 || g_fired_stamp > core_clock().now()) {
		return "the event names the wrong core or time";
	}
	// Asserted again while masked: nothing more until the ACK, which then finds it held. (A PLIC
	// samples a level that stayed high again at the complete; QEMU's only sees it raised.)
	console::uart_thre_irq(false);
	console::uart_thre_irq(true);
	(void)serve_until(kQuiet, [] { return false; });
	if (__atomic_load_n(&c.claims, __ATOMIC_RELAXED) != claims + 1) {
		return "a line was claimed again before its ACK";
	}
	g_intc.ack(source);
	if (!serve_until(kSoon, fired(2))) {
		return "a line raised while masked did not fire after the ACK";
	}
	g_intc.kill(source);
	g_intc.unbind(source);
	(void)serve_until(kQuiet, [] { return false; });
	console::uart_thre_irq(false);
	return g_fired == 2 ? nullptr : "a line fired after its end";
}

const char* lines_test(u32 source, u32& deliveries)
{
	g_line_test = uart_fired;
	const char* bad = nullptr;
	u32 held[layout::MAX_CORES]{}, n = 0;
	// Each core in turn: a silent source bound to every core before it makes it the emptiest.
	// The highest sources are free or idle on the machines we know: no driver has started any
	// device.
	for (u64 m = started_cores(); m != 0 && bad == nullptr; m &= m - 1) {
		const u32 core = u32(__builtin_ctzll(m));
		bad = line_on(core, source);
		deliveries += g_fired;
		const u32 filler = g_intc.max_source() - n;
		u32 got = 0;
		if (bad == nullptr &&
		    (filler <= source || g_intc.bind(filler, 1, 1, got) != core::intc::Status::ok ||
		     got != core)) {
			bad = "a second line did not go to the least-loaded core";
			break;
		}
		held[n++] = filler;
	}
	console::uart_thre_irq(false);
	for (u32 i = 0; i < n && bad == nullptr; i++) {
		g_intc.kill(held[i]);
		g_intc.unbind(held[i]);
	}
	g_line_test = nullptr;
	return bad;
}

} // namespace

void intc_selftest(const boot::BootFacts& f)
{
	char opt[16] = "";
	(void)test_option(f, "kaos.test.intc=", opt, sizeof(opt));
	g_flaw_no_mask = opt[0] == 'n'; // no-mask
	g_kick_test = answer_pings;
	char rounds[8] = "";
	if (test_option(f, "kaos.test.ipi_rounds=", rounds, sizeof(rounds))) {
		g_rounds = 0;
		for (const char* p = rounds; *p >= '0' && *p <= '9'; p++) {
			g_rounds = g_rounds * 10 + u32(*p - '0');
		}
	}
	const u32 cores = on_each_core(ping_all);
	u64 kicks = 0;
	for (const u64 n : g_answered) {
		kicks += n;
	}
	u32 deliveries = 0;
	const bool lines =
	    g_plic.prio != 0 && f.console.irq != 0 && console::sink() == console::Sink::Uart;
	const char* bad = g_unanswered != 0 ? "an IPI was not answered"
	                  : lines           ? lines_test(f.console.irq, deliveries)
	                                    : nullptr;
	if (bad != nullptr) {
		console::printf("intc self-test: %s\n", bad);
	}
	console::printf("KaOS intc: cores=%u kicks=%llu uart_line=%s deliveries=%u selftest=%s\n",
	                cores, ull(kicks), lines ? "yes" : "no", deliveries, bad ? "FAIL" : "ok");
	if (bad != nullptr) {
		kpanic(bad, g_unanswered);
	}
	// ipi-stop: a stopped core answers nothing more. `kaos.test.stop=none` is its control.
	if (opt[0] == 's' && cores > 1) {
		char none[8] = "";
		if (!test_option(f, "kaos.test.stop=", none, sizeof(none))) {
			send_ipi(2, IpiKind::Stop);
		}
		const u64 before = g_ping[0].to[1] + 1;
		g_ping[0].to[1] = before;
		(void)serve_until(5'000'000, [] { return false; });
		send_ipi(2, IpiKind::Kick);
		const bool answered = serve_until(50'000'000, [&] {
			return __atomic_load_n(&g_pong[1].to[0], __ATOMIC_ACQUIRE) == before;
		});
		console::printf("KaOS stop: core 1 %s\n", answered ? "answered" : "silent");
		park_forever();
	}
	g_kick_test = nullptr;
}

#endif

} // namespace kaos::crucible
