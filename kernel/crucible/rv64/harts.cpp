// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Per-core areas, the probes each hart runs on itself, and the secondaries: see harts.hpp.
//
// WHO GAVE UP ON WHOM. Core 0 waits a bounded time for each hart. A hart that comes after that
// must not run: core 0 has reported it absent. Both exchange the start block's `claim`, and the
// first one there decides: a hart that finds it abandoned stops itself, and core 0, finding the
// hart joined, waits for its status.
#include "harts.hpp"

#include "console.hpp"
#include "facts/facts.hpp"
#include "facts/report.hpp"
#include "intc.hpp"
#include "kmem.hpp"
#include "kspace.hpp"
#include "ktest_kernel.hpp"
#include "sbi.hpp"
#include "time.hpp"
#include "trap_kernel.hpp"

using namespace kaos::crucible;

extern "C" {
constinit SecondaryStart g_start_blocks[layout::MAX_CORES]{};
u64 read_vlenb();
u64 guarded_stimecmp();
}

namespace kaos::crucible {
namespace {

using ull = unsigned long long;

constinit u64 g_started = 1;
constinit const boot::BootFacts* g_hart_facts = nullptr;
constinit HartProbe g_core0_probe{};
constinit u32 g_fake_mismatch = 0; // debug: core 1 pretends to differ (D-5)
#if KAOS_DEBUG
// on_each_core's work: `g_work_seq` moves on once per call.
constinit void (*g_work)(u32) = nullptr;
constinit u64 g_work_seq = 0;
constinit u32 g_work_done = 0;
#endif

// The hart in facts.harts[] that is core `core`, or hart_count.
u32 hart_of_core(const boot::BootFacts& f, u32 core)
{
	for (u32 i = 0; i < f.hart_count; i++) {
		if (f.harts[i].usable && f.harts[i].core == core) {
			return i;
		}
	}
	return f.hart_count;
}

// Polls until `done()` or 100 ms by the timebase (§4.7 step 4).
template <class F> bool wait_100ms(u64 hz, F done)
{
	const u64 t0 = time_now();
	while (!done()) {
		if (time_now() - t0 > hz / 10) {
			return done();
		}
	}
	return true;
}

u64 status_of(const SecondaryStart& b)
{
	return __atomic_load_n(&b.status, __ATOMIC_ACQUIRE);
}

long hsm_state(u64 hartid)
{
	const SbiRet r = sbi_call(EID_HSM, HSM_HART_GET_STATUS, hartid);
	return r.error != 0 ? r.error : r.value;
}

// §4.7 step 1: the upper half as the active root has it, plus the image's identity: gigapages
// under Sv39, a 512 GiB leaf under Sv48.
u64 trampoline_build(u64 load_pa, u64 image_size)
{
	const sv::KRoot r = kernel_root();
	const u64* root = static_cast<const u64*>(phys_to_virt(r.root_pa));
	for (u32 i = 256; i < 512; i++) {
		g_trampoline_root[i] = root[i];
	}
	char skip[4] = "";
	if (!(test_option(*g_hart_facts, "kaos.test.skip_trampoline_identity=", skip, sizeof(skip)) &&
	      skip[0] == '1')) {
		const unsigned shift = r.levels == 4 ? 39 : 30;
		for (u64 i = load_pa >> shift; i <= (load_pa + image_size - 1) >> shift; i++) {
			g_trampoline_root[i] = pte_leaf(i << shift, PTE_IDENT_RWX);
		}
	}
	return image_pa(g_trampoline_root);
}

void trampoline_drop_identity()
{
	for (u32 i = 0; i < 256; i++) {
		g_trampoline_root[i] = 0;
	}
}

// The debug kernel's check of this hart's own compare: armed 1 ms ahead, STIP rises.
bool timer_works()
{
#if KAOS_DEBUG
	constexpr u64 kStip = u64{1} << 5;
	auto& clk = core_clock();
	const u64 when = clk.now() + 1'000'000;
	clk.arm(when);
	u64 sip = 0;
	while ((sip & kStip) == 0) {
		if (clk.now() > when + 50'000'000) {
			return false;
		}
		asm volatile("csrr %0, sip" : "=r"(sip)); // no wfi: a dead compare would never wake it
	}
	return clk.now() >= when && clk.take();
#else
	return true;
#endif
}

[[noreturn]] void hart_stop()
{
	frame_cache_drain();
	(void)sbi_call(EID_HSM, HSM_HART_STOP);
	park_forever(); // only if the firmware refused
}

void not_started(boot::Report& report, u64 hartid, const char* what, long error, long state)
{
	console::printf("%s hart %llu error %ld state %ld\n", what, ull(hartid), error, state);
	report.add(boot::ReportKind::HartStartFailed, boot::Severity::Degraded, u32(hartid), u64(error),
	           u64(state), "%s hart %llu", what, ull(hartid));
}

// §4.7 steps 2-4 for one core. True when it is up.
bool start_one(const boot::BootFacts& f, u32 core, const SecondaryStart& common,
               boot::Report& report)
{
	SecondaryStart& b = g_start_blocks[core];
	const Core& rec = core_record(core);
	const u64 hartid = rec.hartid;
	b = common;
	b.stack_top = rec.kstack_top;
	b.core = rec.self;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	const SbiRet r =
	    sbi_call(EID_HSM, HSM_HART_START, hartid,
		         image_pa(reinterpret_cast<const void*>(&_secondary_start)), image_pa(&b));
	if (r.error != 0) {
		not_started(report, hartid, "HART_START_FAILED", r.error, hsm_state(hartid));
		return false;
	}
	(void)wait_100ms(f.timebase_hz, [&] { return status_of(b) != StartNone; });
	const auto settled = [&] { return status_of(b) == StartUp || status_of(b) == StartBad; };
	if (!wait_100ms(f.timebase_hz, settled)) {
		if (__atomic_exchange_n(&b.claim, u32(ClaimAbandoned), __ATOMIC_ACQ_REL) != ClaimJoined) {
			not_started(report, hartid, "HART_NO_ARRIVAL", 0, hsm_state(hartid));
			return false;
		}
		while (!settled()) { // it joined first: its status follows at once
		}
	}
	if (status_of(b) == StartUp) {
		return true;
	}
	const u32 d = b.detail;
	(void)wait_100ms(f.timebase_hz, [&] { return hsm_state(hartid) == HSM_STOPPED; });
	console::printf("HART_CLASS_MISMATCH hart %llu:%s%s%s%s state %ld\n", ull(hartid),
	                d & MismatchVlenb ? " vlenb" : "", d & MismatchAsid ? " asid" : "",
	                d & MismatchCache ? " cache" : "", d & MismatchSstc ? " sstc" : "",
	                hsm_state(hartid));
	report.add(boot::ReportKind::HartExcluded, boot::Severity::Degraded, u32(hartid),
	           u64(boot::HartReject::ClassMismatch), d, "HART_CLASS_MISMATCH hart %llu",
	           ull(hartid));
	return false;
}

[[maybe_unused]] u32 parse_fake(const boot::BootFacts& f)
{
	char v[8] = "";
	if (!test_option(f, "kaos.test.fake_mismatch=", v, sizeof(v))) {
		return 0;
	}
	return v[0] == 'v'   ? MismatchVlenb
	       : v[0] == 'a' ? MismatchAsid
	       : v[0] == 'c' ? MismatchCache
	       : v[0] == 's' ? MismatchSstc
	                     : 0;
}

#if KAOS_TRAP_FLAWS
// Deeper than the stack is long; the volatile depth keeps the compiler from seeing the end.
[[gnu::noinline]] u64 recurse(volatile u64* depth)
{
	volatile u64 frame[32];
	frame[0] = *depth;
	if (*depth == ~u64{0}) {
		return frame[0];
	}
	*depth = *depth + 1;
	return recurse(depth) + frame[0];
}
void overflow_core1(u32 core)
{
	if (core == 1) { // boot-qemu-stack-guard
		volatile u64 depth = 0;
		depth = recurse(&depth);
	}
}
#endif

// The scheduler's idle loop replaces this (D-86). SIE is 0: an interrupt only wakes wfi, and one
// that is already pending keeps it from sleeping, so nothing sent before it is missed.
[[noreturn]] void idle([[maybe_unused]] u32 core)
{
#if KAOS_DEBUG
	u64 seen = 0;
#endif
	for (;;) {
#if KAOS_DEBUG
		if (const u64 seq = __atomic_load_n(&g_work_seq, __ATOMIC_ACQUIRE); seq != seen) {
			seen = seq;
			g_work(core);
			__atomic_fetch_add(&g_work_done, 1, __ATOMIC_RELEASE);
		}
#endif
		g_tlb.answer_remote(); // never sleep on a request (LLD-01.5 §4.7)
		asm volatile("wfi");
		intc_dispatch(read_sip());
	}
}

} // namespace

void percore_init(const boot::BootFacts& f)
{
	for (u32 i = 0; i < f.cores; i++) {
		const uptr area = layout::percore(i);
		kmap_fresh(area + layout::PERCORE_KSTACK, layout::KSTACK_SIZE);
		kmap_fresh(area + layout::PERCORE_ESTACK, layout::ESTACK_SIZE);
		if (i != 0) {
			kmap_fresh(area + layout::PERCORE_RECORD, sizeof(Core));
		}
		Core& c = core_record(i);
		c.self = reinterpret_cast<uptr>(&c);
		c.index = i;
		c.hartid = f.harts[hart_of_core(f, i)].hartid;
		c.kstack_top = area + layout::PERCORE_KSTACK_TOP;
		c.kstack_limit = area + layout::PERCORE_KSTACK;
		c.emergency_top = area + layout::PERCORE_ESTACK_TOP;
	}
}

HartProbe hart_probe(const boot::BootFacts& f, u32 hart)
{
	const boot::HartFacts& h = f.harts[hart];
	HartProbe p;
	p.sstc = h.ext.has(boot::Ext::sstc) && guarded_stimecmp() == 0;
	p.cache = cache_probe(f, hart);
	p.vlenb = h.ext.has(boot::Ext::v) ? read_vlenb() : 0;
	p.asid_bits = probe_asid_bits();
	return p;
}

u32 compare_probes(const HartProbe& core0, const HartProbe& mine)
{
	return (mine.vlenb != core0.vlenb ? MismatchVlenb : 0) |
	       (mine.asid_bits != core0.asid_bits ? MismatchAsid : 0) |
	       (mine.cache != core0.cache ? MismatchCache : 0) |
	       (mine.sstc != core0.sstc ? MismatchSstc : 0);
}

u64 started_cores()
{
	return __atomic_load_n(&g_started, __ATOMIC_ACQUIRE);
}

#if KAOS_DEBUG
u32 on_each_core(void (*fn)(u32 core))
{
	const u32 others = u32(__builtin_popcountll(started_cores())) - 1;
	g_work = fn;
	__atomic_store_n(&g_work_done, 0, __ATOMIC_RELAXED);
	__atomic_fetch_add(&g_work_seq, 1, __ATOMIC_RELEASE);
	send_ipi(started_cores() & ~u64{1}, IpiKind::Kick);
	fn(0);
	while (__atomic_load_n(&g_work_done, __ATOMIC_ACQUIRE) != others) {
		poll_remote_work();
	}
	return others + 1;
}
#endif

void harts_start(const boot::BootFacts& f, const HartProbe& core0, u64 load_pa, u64 image_size,
                 boot::Report& report)
{
	g_hart_facts = &f;
	g_core0_probe = core0;
	g_fake_mismatch = parse_fake(f);
	u32 up = 1;
	if (f.cores > 1 && console::sbi().hsm && console::sbi().ipi) { // else report_boot said so
		const u64 mode = g_vm_mode == VmMode::Sv48 ? SATP_MODE_SV48 : SATP_MODE_SV39;
		SecondaryStart common{};
		common.satp_trampoline = mode | (trampoline_build(load_pa, image_size) >> 12);
		common.satp_kernel = mode | (kernel_root().root_pa >> 12);
		common.entry = reinterpret_cast<uptr>(&secondary_main);
		common.kernel_offset = layout::KERNEL_LINK_BASE - load_pa;
		for (u32 i = 1; i < f.cores; i++) {
			if (start_one(f, i, common, report)) {
				__atomic_fetch_or(&g_started, u64(1) << i, __ATOMIC_RELEASE);
				up++;
				console::printf("KaOS core %u: hart %llu status=2\n", i,
				                ull(core_record(i).hartid));
			}
		}
		trampoline_drop_identity();
	}
	// Core order is the devicetree's order with the boot hart first; the usable harts of the
	// machines we know are listed in hart order.
	bool order = core_record(0).hartid == f.boot_hart;
	for (u32 i = 2; i < f.cores; i++) {
		order = order && core_record(i - 1).hartid < core_record(i).hartid;
	}
	console::printf("KaOS harts: up %u of %u order=%s asid_bits=%u vlenb=%llu\n", up, f.cores,
	                order ? "ok" : "other", core0.asid_bits, ull(core0.vlenb));

#if KAOS_TRAP_FLAWS
	char v[16] = "";
	if (test_option(f, "kaos.test=", v, sizeof(v)) && v[0] == 'g') { // guard
		char flaw[4] = "";
		if (test_option(f, "kaos.flaw=", flaw, sizeof(flaw)) && flaw[0] == '9') {
			kmap_fresh(layout::percore(1), PAGE_SIZE); // the control: no guard below the stack
		}
		(void)on_each_core(overflow_core1);
	}
#endif
}

} // namespace kaos::crucible

// §4.7: a secondary in C++, on its own stack, with trap_entry installed.
extern "C" [[noreturn]] void secondary_main(u64 hartid, Core* core)
{
	SecondaryStart& b = g_start_blocks[core->index];
	const kaos::boot::BootFacts& f = *g_hart_facts;
	trap_init(*core);
	if (hartid != core->hartid) {
		kpanic("a hart started as another", hartid);
	}
	HartProbe mine = hart_probe(f, hart_of_core(f, u32(core->index)));
	u32 differs = compare_probes(g_core0_probe, mine);
	if (core->index == 1 && g_fake_mismatch != 0) {
		mine.vlenb ^= g_fake_mismatch & MismatchVlenb ? 0x40u : 0u;
		mine.asid_bits ^= g_fake_mismatch & MismatchAsid ? 1u : 0u;
		if (g_fake_mismatch & MismatchCache) {
			mine.cache.cbom_block = u16(mine.cache.cbom_block + 1);
		}
		mine.sstc = mine.sstc != ((g_fake_mismatch & MismatchSstc) != 0);
		differs = compare_probes(g_core0_probe, mine);
	}
	if (differs == 0) {
		timer_init(f.timebase_hz);
		intc_init_core(f, hart_of_core(f, u32(core->index)));
		if (!timer_works()) {
			kpanic("a secondary's timer does not fire", hartid);
		}
	}
	if (__atomic_exchange_n(&b.claim, u32(ClaimJoined), __ATOMIC_ACQ_REL) == ClaimAbandoned) {
		hart_stop(); // core 0 gave up on this hart and reported it
	}
	if (differs != 0) { // KD-19's second line: a hart of another class
		b.detail = differs;
		__atomic_store_n(&b.status, u64(StartBad), __ATOMIC_RELEASE);
		hart_stop();
	}
	__atomic_store_n(&b.status, u64(StartUp), __ATOMIC_RELEASE);
	idle(u32(core->index));
}
