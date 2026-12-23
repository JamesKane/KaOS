// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The PLIC (LLD-01.4 §2.1, §4.2) with SBI IPIs, or the APLIC and the IMSIC (§2.2, §2.3, §4.3) with
// their own, and the self-test: see intc.hpp.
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
constexpr u32 APLIC_MAX_SOURCES = 1023, IMSIC_MAX_IDS = 2047;
constexpr u64 APLIC_DOMAINCFG = 0, APLIC_SOURCECFG = 0x4, APLIC_SETIENUM = 0x1EDC,
              APLIC_CLRIENUM = 0x1FDC, APLIC_SETIPNUM_LE = 0x2000, APLIC_GENMSI = 0x3000,
              APLIC_TARGET = 0x3004;
constexpr u32 DOMAINCFG_IE = 1u << 8, DOMAINCFG_DM = 1u << 2, DOMAINCFG_BE = 1u << 0;
constexpr u32 APLIC_HART_SHIFT = 18, GENMSI_BUSY = 1u << 12;
constexpr u64 ISEL_EIDELIVERY = 0x70, ISEL_EITHRESHOLD = 0x72, ISEL_EIP = 0x80, ISEL_EIE = 0xC0;
constexpr u32 PLIC_PRIO_MASKED = 0, PLIC_PRIO_ON = 1, PLIC_THRESHOLD_OPEN = 0;

struct Plic {
	uptr prio, enable, context; // the three windows' KVAs; 0: no PLIC
};
constinit Plic g_plic{};
struct Aia {
	uptr aplic;                 // the S-level domain's window; 0: no AIA
	uptr file[boot::MAX_HARTS]; // each usable hart's interrupt file
};
constinit Aia g_aia{};
constinit u16 g_eiid_map[layout::MAX_CORES][core::intc::EIID_COUNT]{};
// The lines' of messages, EIID_COUNT a core; and the identities each core is to keep off.
constinit LineSlot* g_msi_lines = nullptr;
constexpr u32 EIE_WORDS = core::intc::EIID_COUNT / 64;
constinit u64 g_eie_off[layout::MAX_CORES][EIE_WORDS]{};
constinit u64 g_file_pa[layout::MAX_CORES]{};
constinit LineSlot g_lines[PLIC_MAX_SOURCES + 1]{};
constinit u64 g_line_table_lock = 0;
constinit bool g_ipi_ready = false;
constinit u64 g_stopped = 0; // cores that have obeyed a Stop

#if KAOS_DEBUG
constinit bool g_flaw_no_mask = false;   // intc_selftest's controls
constinit bool g_flaw_no_repend = false; // an ACK does not look at the level again
constinit void (*g_kick_test)() = nullptr;
constinit void (*g_line_test)(LineSlot&, u64) = nullptr;
#endif

// The hart's own interrupt file, a register at a time.
void imsic_write(u64 reg, u64 v)
{
	asm volatile("csrw 0x150, %0\n\tcsrw 0x151, %1" : : "r"(reg), "r"(v));
}
u64 imsic_read(u64 reg)
{
	u64 v;
	asm volatile("csrw 0x150, %1\n\tcsrr %0, 0x151" : "=r"(v) : "r"(reg));
	return v;
}
u32 imsic_claim() // stopei: the best identity pending, which is not so any more; 0: none
{
	u64 v;
	asm volatile("csrrw %0, 0x15C, zero" : "=r"(v) : : "memory");
	return u32(v >> 16);
}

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

	u32 claim()
	{
		if (g_aia.aplic != 0) {
			const u32 id = imsic_claim();
			io_full_fence(); // the claim before what its sender wrote is read
			return id;
		}
		return mmio::read32(reg32(claim_reg(intc(self()).plic_ctx)));
	}
	void line_complete(u32 s)
	{
		if (g_aia.aplic == 0) { // else the claim was all
			mmio::write32_relaxed(reg32(claim_reg(intc(self()).plic_ctx)), s);
		}
	}
	// The priority, not the enable bit: one store, no lock, and the gateway holds what arrives.
	void line_mask(u32 s)
	{
#if KAOS_DEBUG
		if (g_flaw_no_mask) {
			return;
		}
#endif
		if (g_aia.aplic != 0) {
			mmio::write32_relaxed(reg32(g_aia.aplic + APLIC_CLRIENUM), s);
			return;
		}
		mmio::write32_relaxed(reg32(g_plic.prio + 4 * u64(s)), PLIC_PRIO_MASKED);
	}
	// The APLIC forgets a level when it has sent its message, so one that is up still is made
	// pending by hand; the write does nothing if it is not.
	void line_unmask(u32 s)
	{
		if (g_aia.aplic != 0) {
			bool level = g_lines[s].trigger == core::intc::Trigger::LevelHigh ||
			             g_lines[s].trigger == core::intc::Trigger::LevelLow;
#if KAOS_DEBUG
			level = level && !g_flaw_no_repend;
#endif
			if (level) {
				mmio::write32(reg32(g_aia.aplic + APLIC_SETIPNUM_LE), s);
			}
			mmio::write32(reg32(g_aia.aplic + APLIC_SETIENUM), s);
			return;
		}
		mmio::write32(reg32(g_plic.prio + 4 * u64(s)), PLIC_PRIO_ON);
	}
	// Under the line table lock: the enable word is shared by 32 sources. The complete after the
	// enable frees a claim whose own complete an unroute cut off (the PLIC ignores a complete from
	// a context where the source is not enabled); with nothing in flight it does nothing.
	void line_route(u32 s, u32 core, u16 eiid)
	{
		if (g_aia.aplic != 0) {
			mmio::write32(aplic_of(APLIC_SOURCECFG, s), u32(g_lines[s].trigger));
			mmio::write32(aplic_of(APLIC_TARGET, s),
			              intc(core).hart_index << APLIC_HART_SHIFT | eiid);
			return;
		}
		const u32 ctx = intc(core).plic_ctx;
		volatile u32* w = reg32(enable_word(ctx, s));
		mmio::write32(w, mmio::read32(w) | 1u << (s % 32));
		mmio::write32(reg32(claim_reg(ctx)), s);
	}
	static volatile u32* aplic_of(u64 table, u32 s)
	{
		return reg32(g_aia.aplic + table + 4 * u64(s - 1));
	}
	void line_unroute(u32 s, u32 core)
	{
		if (g_aia.aplic != 0) {
			mmio::write32(aplic_of(APLIC_SOURCECFG, s), 0);
			mmio::write32(aplic_of(APLIC_TARGET, s), 0);
			return;
		}
		volatile u32* w = reg32(enable_word(intc(core).plic_ctx, s));
		mmio::write32(w, mmio::read32(w) & ~(1u << (s % 32)));
	}
	// §4.9. Only its own core can turn an identity on or off: another asks it to look at the words.
	void msi_mask(u32 core, u32 id)
	{
		__atomic_fetch_or(&g_eie_off[core][id / 64], u64(1) << (id % 64), __ATOMIC_ACQ_REL);
		msi_tell(core);
	}
	void msi_unmask(u32 core, u32 id)
	{
		const u64 bit = u64(1) << (id % 64);
		if ((__atomic_fetch_and(&g_eie_off[core][id / 64], ~bit, __ATOMIC_ACQ_REL) & bit) != 0) {
			msi_tell(core);
		}
	}
	void msi_tell(u32 core);
	void msi_sync()
	{
		const u32 most = intc(self()).eiids;
		for (u32 w = 0; w < EIE_WORDS && w * 64 <= most; w++) {
			const u64 off = __atomic_load_n(&g_eie_off[self()][w], __ATOMIC_ACQUIRE);
			imsic_write(ISEL_EIE + u64(w) * 2, eie_word(w, most) & ~off);
		}
	}
	static u64 eie_word(u32 w, u32 most) // the identities 1 to `most`
	{
		const u64 upto = most >= w * 64 + 63 ? ~u64{0} : (u64(2) << (most - w * 64)) - 1;
		return w == 0 ? upto & ~u64{1} : upto;
	}
	u64 msi_address(u32 core) { return g_file_pa[core]; }
	[[noreturn]] void bad_source(u32 s) { kpanic("an unknown interrupt source was claimed", s); }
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
		if (g_aia.aplic != 0) {
			write_ipi(cores);
			return;
		}
		full_fence(); // the kinds words before firmware's write
		if (const long e = sbi_ipi(cores); e != 0) {
			kpanic("SBI send_ipi failed", u64(e)); // a lost shootdown cannot be recovered
		}
	}
	// Each write comes after the kinds words (`fence w, o`).
	void write_ipi(u64 cores)
	{
		for (u64 m = cores; m != 0; m &= m - 1) {
			mmio::write32(reg32(intc(u32(__builtin_ctzll(m))).imsic_va), core::intc::EIID_IPI);
		}
	}
	void clear_ipi() // AIA's was cleared by its claim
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

void KernelIntcPlatform::msi_tell(u32 core)
{
	if (core == self()) {
		msi_sync();
	} else {
		g_intc.send_ipi(u64(1) << core, IpiKind::Msi);
	}
}

uptr map_window(u64 pa, u64 len, u64 perm)
{
	const u64 page = pa & ~(PAGE_SIZE - 1);
	const uptr va = kmap_device(page, (pa + len - page + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1), perm);
	if (va == 0) {
		kpanic("the interrupt controller cannot be mapped", pa);
	}
	return va + (pa - page);
}

// §4.3, steps 1 to 4. Nothing is active before a line is bound.
void aplic_init(const boot::BootFacts& f, u64 perm)
{
	const boot::IntcFacts& in = f.intc;
	if (in.aplic_sources == 0 || in.aplic_sources > APLIC_MAX_SOURCES) {
		kpanic("APLIC source count", in.aplic_sources);
	}
	if (in.imsic_ids <= core::intc::EIID_FIRST || in.imsic_ids > IMSIC_MAX_IDS) {
		kpanic("IMSIC identity count", in.imsic_ids);
	}
	for (u32 i = 0; i < f.hart_count; i++) {
		if (f.harts[i].usable) {
			g_aia.file[i] = map_window(f.harts[i].imsic_s_file_pa, PAGE_SIZE, perm);
		}
	}
	const uptr aplic = map_window(in.aplic_base, APLIC_TARGET + 4 * u64(in.aplic_sources), perm);
	mmio::write32(reg32(aplic + APLIC_DOMAINCFG), 0);
	for (u32 s = 1; s <= in.aplic_sources; s++) { // those of another domain ignore it
		mmio::write32(reg32(aplic + APLIC_CLRIENUM), s);
		mmio::write32(reg32(aplic + APLIC_SOURCECFG + 4 * u64(s - 1)), 0);
	}
	mmio::write32(reg32(aplic + APLIC_DOMAINCFG), DOMAINCFG_IE | DOMAINCFG_DM);
	const u32 cfg = mmio::read32(reg32(aplic + APLIC_DOMAINCFG));
	if ((cfg & DOMAINCFG_DM) == 0 || (cfg & DOMAINCFG_BE) != 0) {
		kpanic("the APLIC sends no messages", cfg);
	}
	g_aia.aplic = aplic;
	u64 pages = 1;
	while (pages * PAGE_SIZE < sizeof(LineSlot) * core::intc::EIID_COUNT * f.hart_count) {
		pages *= 2;
	}
	const u32 p = frames_alloc(pages);
	if (p == 0) {
		kpanic("no frames for the message lines", pages);
	}
	g_msi_lines = static_cast<LineSlot*>(phys_to_virt(mem::pa_of(p)));
	for (u32 i = 0; i < core::intc::EIID_COUNT * f.hart_count; i++) {
		g_msi_lines[i].core = core::intc::NO_CORE;
	}
	g_intc.init_msi(g_msi_lines);
}

// What the APLIC calls the hart whose file is at `pa` (the AIA specification §3.6).
u32 hart_index_of(const boot::IntcFacts& in, u64 pa)
{
	const u64 groups = (u64(1) << in.group_bits) - 1, harts = (u64(1) << in.hart_bits) - 1;
	const u32 low = 12 + in.guest_bits;
	const u64 g = pa >> in.group_shift & groups, h = pa >> low & harts;
	const u64 base = in.imsic_base[0] & ~(groups << in.group_shift);
	if ((base | g << in.group_shift | h << low) != pa) {
		kpanic("an interrupt file is not where the APLIC writes", pa);
	}
	return u32(g << in.hart_bits | h);
}

// This hart's file: every identity its map has is on from the start, and masking is the APLIC's.
void imsic_init_core(const boot::BootFacts& f, u32 hart, CoreIntc& c)
{
	c.hart_index = hart_index_of(f.intc, f.harts[hart].imsic_s_file_pa);
	c.imsic_va = g_aia.file[hart];
	const u32 most = core::intc::EIID_COUNT - 1;
	c.eiids = f.intc.imsic_ids < most ? f.intc.imsic_ids : most;
	c.eiid_map = g_eiid_map[g_platform.self()];
	g_file_pa[g_platform.self()] = f.harts[hart].imsic_s_file_pa;
	imsic_write(ISEL_EIDELIVERY, 0);
	for (u32 id = 0; id <= f.intc.imsic_ids; id += 64) {
		const u64 on = id <= c.eiids ? KernelIntcPlatform::eie_word(id / 64, c.eiids) : 0;
		imsic_write(ISEL_EIP + u64(id / 64) * 2, 0); // the even ones: 64 bits each
		imsic_write(ISEL_EIE + u64(id / 64) * 2, on);
	}
	imsic_write(ISEL_EITHRESHOLD, 0);
	imsic_write(ISEL_EIDELIVERY, 1);
}

// §4.3 step 5: a message of the APLIC's reaches this hart. Only M-mode can set where they go.
void msi_check(const boot::BootFacts& f, const CoreIntc& c)
{
	u32 to = c.hart_index;
#if KAOS_DEBUG
	char wrong[8] = "";
	to += test_option(f, "kaos.test.genmsi=", wrong, sizeof(wrong)) ? 1 : 0;
#else
	(void)f;
#endif
	volatile u32* const genmsi = reg32(g_aia.aplic + APLIC_GENMSI);
	mmio::write32(genmsi, to << APLIC_HART_SHIFT | core::intc::EIID_PROBE);
	const auto here = [] { return (imsic_read(ISEL_EIP) >> core::intc::EIID_PROBE & 1) != 0; };
	const u64 end = core_clock().now() + 1'000'000;
	while (((mmio::read32(genmsi) & GENMSI_BUSY) != 0 || !here()) && core_clock().now() < end) {
	}
	if (!here()) {
		kpanic("INTC_MSI_ADDRESS: the APLIC's messages do not reach this hart", to);
	}
	while (imsic_claim() != 0) {
	}
}

} // namespace

void intc_init(const boot::BootFacts& f, bool svpbmt)
{
	const boot::IntcFacts& in = f.intc;
	const u64 perm = PTE_KERN_RW | (svpbmt ? sv::PBMT_IO << sv::PTE_PBMT_SHIFT : 0);
	const bool aia = in.kind == boot::IntcKind::AiaMsi;
	if (!aia && in.kind != boot::IntcKind::Plic) {
		return;
	}
	g_intc.init(aia ? in.aplic_sources : in.plic_ndev);
	for (u32 i = 0; i < f.n_irq_specs; i++) {
		g_intc.set_trigger(f.irq_specs[i].source, core::intc::trigger_of(f.irq_specs[i].dt_type));
	}
	if (aia) {
		aplic_init(f, perm);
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
	g_plic.prio = map_window(in.plic_base, 4 * u64(in.plic_ndev + 1), perm);
	g_plic.enable = map_window(in.plic_base + PLIC_ENABLES, PLIC_ENABLE_STRIDE * contexts, perm);
	g_plic.context = map_window(in.plic_base + PLIC_CONTEXTS, PLIC_CONTEXT_STRIDE * contexts, perm);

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
	if (g_aia.aplic != 0) {
		imsic_init_core(f, hart, c);
		if (hart == f.boot_index) {
			msi_check(f, c);
		}
	}
	const bool lines = g_plic.prio != 0 || g_aia.aplic != 0;
	asm volatile("csrs sie, %0" : : "r"(SIP_SSIP | (lines ? SIP_SEIP : 0)));
	__atomic_store_n(&g_ipi_ready, true, __ATOMIC_RELEASE);
}

void intc_dispatch(u64 sip)
{
	if (sip & SIP_SSIP) {
		g_intc.take_ipi();
	}
	if ((sip & SIP_SEIP) && (g_plic.prio != 0 || g_aia.aplic != 0)) {
		g_intc.take_lines();
	}
}

core::intc::Status KernelPlatform::line_bind(u32 source, u32 owner, u64 gen, u32& core)
{
	return g_intc.bind(source, owner, gen, core);
}
core::intc::Status KernelPlatform::msi_bind(u32 wanted, u32 owner, u64 gen, u32& core, u32& source,
                                            u64& address)
{
	const core::intc::Status s = g_intc.bind_msi(wanted, owner, gen, core, source);
	if (s == core::intc::Status::ok) {
		address = g_platform.msi_address(core);
	}
	return s;
}
void KernelPlatform::line_ack(u32 source, bool open)
{
	g_intc.ack(source, open);
}
void KernelPlatform::line_mask(u32 source)
{
	g_intc.mask(source);
}
void KernelPlatform::line_open(u32 source)
{
	g_intc.open(source);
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
	if (g_aia.aplic != 0) {
		g_platform.write_ipi(others);
	} else {
		full_fence();
		(void)sbi_ipi(others); // best effort: this core is already panicking
	}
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
	// samples a level that stayed high again at the complete; QEMU's only sees it raised. With AIA
	// it stays up, for the ACK alone to find.)
	if (g_aia.aplic == 0) {
		console::uart_thre_irq(false);
		console::uart_thre_irq(true);
	}
	(void)serve_until(kQuiet, [] { return false; });
	if (__atomic_load_n(&c.claims, __ATOMIC_RELAXED) != claims + 1) {
		return "a line was claimed again before its ACK";
	}
	g_intc.ack(source);
	if (!serve_until(kSoon, fired(2))) {
		return "a line still up did not fire after the ACK";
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
	g_flaw_no_mask = opt[0] == 'n' && opt[3] == 'm';   // no-mask
	g_flaw_no_repend = opt[0] == 'n' && opt[3] == 'r'; // no-repend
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
	    g_intc.max_source() != 0 && f.console.irq != 0 && console::sink() == console::Sink::Uart;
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
