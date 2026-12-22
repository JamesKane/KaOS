// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The trap path's kernel side (LLD-01.2 §4.4, §4.5, §4.8, §4.9): trap_user's decoding and the
// upcall, trap_kernel's fixups and panics, exit_to_user, the FP and vector switch over the core
// record, and the CMO and Svpbmt probes under the trap guard (LLD-01.3 §4.7, §4.8).
#include "boot.hpp"
#include "facts/facts.hpp"
#include "intc.hpp"
#include "kmem.hpp"
#include "kspace.hpp"
#include "kthreads.hpp"
#include "kworld.hpp"
#include "panic.hpp"
#include "trap_kernel.hpp"

#include <crucible/barrier.hpp>
#include <enter.hpp>
#include <kaos/memory/frame.hpp>

using namespace kaos::crucible;
using namespace kaos::crucible::rv64;

extern "C" {
extern const UfixRecord __ex_table_start[], __ex_table_end[];
extern const UfixRecord __ex_guard_start[], __ex_guard_end[];
[[noreturn]] void exit_full(Core*, Frame*, u64 sstatus);
[[noreturn]] void exit_short(Core*, Frame*, u64 sstatus);
void fp_save(FpArea*);
void fp_restore(const FpArea*);
void fp_zero();
void vec_save(VecCsrs*, void* regs, u64 vlenb);
void vec_restore(const VecCsrs*, const void* regs, u64 vlenb);
void vec_zero();
u64 guarded_cbo_clean(void*);
u64 guarded_cbo_zero(void*);
u64 guarded_load(const void*);
void trap_entry();
#if KAOS_TRAP_FLAWS
u32 g_trap_flaw;
#endif
}

namespace kaos::crucible {

namespace {
constinit TrapTap g_tap = nullptr;

inline u64 csr_sstatus()
{
	u64 v;
	asm volatile("csrr %0, sstatus" : "=r"(v));
	return v;
}

[[noreturn]] void panic_frame(const char* what, const Frame& f)
{
	using ull = unsigned long long;
	panic(PanicReason::KernelTrap, {f.pc, f.scause, f.stval}, &f,
	      "%s scause=0x%016llx sepc=0x%016llx stval=0x%016llx ra=0x%016llx sp=0x%016llx", what,
	      ull(f.scause), ull(f.pc), ull(f.stval), ull(f.x[reg(1)]), ull(f.x[reg(2)]));
}

// The §4.10 routines, for the generic switch in trap.hpp.
struct KernelHw {
	static void* vec_regs(ThreadContext& t)
	{
		return g_vlenb <= VEC_INLINE_MAX_VLENB ? static_cast<void*>(t.vec_inline)
		                                       : phys_to_virt(t.vec_ext << 12);
	}
	void fp_save(FpArea& a)
	{
		::fp_save(&a);
		g_trap_stats.fp_saves++;
	}
	void fp_restore(const FpArea& a)
	{
		::fp_restore(&a);
		g_trap_stats.fp_restores++;
	}
	void fp_zero()
	{
		::fp_zero();
		g_trap_stats.fp_zeroes++;
	}
	void vec_save(ThreadContext& t)
	{
		::vec_save(&t.vcsr, vec_regs(t), g_vlenb);
		g_trap_stats.vec_saves++;
	}
	void vec_restore(const ThreadContext& t)
	{
		::vec_restore(&t.vcsr, vec_regs(const_cast<ThreadContext&>(t)), g_vlenb);
		g_trap_stats.vec_restores++;
	}
	void vec_zero()
	{
		::vec_zero();
		g_trap_stats.vec_zeroes++;
	}
};

CoreCtx load(const Core& c)
{
	return {{c.fp_owner, c.fp_owner_serial}, {c.vec_owner, c.vec_owner_serial}};
}
void store(Core& c, const CoreCtx& x)
{
	c.fp_owner = x.fp.koid;
	c.fp_owner_serial = x.fp.serial;
	c.vec_owner = x.vec.koid;
	c.vec_owner_serial = x.vec.serial;
}

} // namespace

constinit u64 g_vlenb = 0;
constinit TrapStats g_trap_stats{};

void set_trap_tap(TrapTap tap)
{
	g_tap = tap;
}

void trap_init(Core& c)
{
	c.fp_owner = OWNER_NONE;
	c.vec_owner = OWNER_NONE;
	c.loaded = 0;
	asm volatile("csrw sscratch, zero\n\tcsrw stvec, %0" : : "r"(&trap_entry) : "memory");
}

void set_vlenb(u64 v)
{
	g_vlenb = v > kVlenbMax ? 0 : v; // §3.4
}

void ctx_leave(Core& c, ThreadSlot& slot)
{
	ThreadContext& t = KernelThreads::saved(slot);
	KernelHw hw;
	CoreCtx x = load(c);
#if KAOS_TRAP_FLAWS
	if (g_trap_flaw == 7 && field_fs(t.frame.sstatus) != XState::Dirty) {
		hw.fp_save(t.fp); // saves always
	}
#endif
	rv64::ctx_leave(hw, x, t, slot.header.koid);
	store(c, x);
	c.loaded = 0;
}

namespace {
void ctx_enter(Core& c, const ThreadContext& t, u64 koid)
{
	KernelHw hw;
	CoreCtx x = load(c);
#if KAOS_TRAP_FLAWS
	if (g_trap_flaw == 3 && t.fs == XState::Initial) {
		x.fp = OWNER_IS_ZERO; // fp_zero skipped
	}
#endif
#if KAOS_TRAP_FLAWS
	if (g_trap_flaw == 10 && x.fp.koid == koid) {
		x.fp.serial = t.fp_serial; // the owner by koid alone
	}
#endif
	rv64::ctx_enter(hw, x, t, koid);
	store(c, x);
}
} // namespace

[[noreturn]] void exit_to_user(Core& c, ThreadSlot& slot, ExitKind k)
{
	ThreadContext& t = KernelThreads::saved(slot);
	const u64 me = reinterpret_cast<uptr>(&slot);
	c.current = me;
	if (c.loaded != me) { // step 1
		if (c.loaded != 0) {
			kpanic("a thread's registers were not saved", c.loaded);
		}
		ctx_enter(c, t, slot.header.koid);
		c.loaded = me;
	}
	g_tlb.enter_space(KernelThreads::domain_at(slot.domain).space); // step 2
	// Step 4: a request that came during this step is answered now; one that comes later traps
	// right after the sret.
	g_tlb.answer_remote();
	object::step_end<KernelWorld>(); // LLD-02.3 §4.16 rule 3
	const u64 s = compose_sstatus(csr_sstatus(), exit_fs(t), exit_vs(t));
	c.cur_frame = reinterpret_cast<uptr>(&t.frame);
	if (k == ExitKind::Short) {
		t.frame.flags |= FLAG_SHORT;
		exit_short(&c, &t.frame, s);
	}
	t.frame.flags &= ~u64(FLAG_SHORT);
#if KAOS_TRAP_FLAWS
	if (g_trap_flaw == 13 && (t.frame.flags & FLAG_REWOUND) != 0 &&
	    t.frame.x[reg(17)] == KAOS_SYS_ADDR_WAIT) {
		t.frame.x[reg(17)] = 0; // the control: a call that is made again has lost its number
	}
#endif
	exit_full(&c, &t.frame, s);
}

bool user_range_ok(uptr u, std::size_t n)
{
	const uptr top = g_vm_mode == VmMode::Sv48 ? uptr(1) << 47 : uptr(1) << 38;
	return u >= layout::USER_BASE && n <= top && u <= top - n;
}

// LLD-01.3 §4.7, §4.8 on this hart: each CMO under the guard; senvcfg for U-mode; the Svpbmt
// probe through a scratch NC translation of a fresh frame.
CacheFacts cache_probe(const boot::BootFacts& f, u32 hart)
{
	CacheFacts out{};
	const boot::HartFacts& h = f.harts[hart];
	const u32 p = frame_alloc(true);
	if (p == 0) {
		kpanic("cache probe: no frame", 0);
	}
	void* page = phys_to_virt(mem::pa_of(p));
	const u16 cbom = f.opt.cbom ? f.opt.cbom : h.cbom;
	if (h.ext.has(boot::Ext::zicbom) && cbom && guarded_cbo_clean(page) == 0) {
		out.cbom_block = cbom;
	}
	if (h.ext.has(boot::Ext::zicboz) && h.cboz && guarded_cbo_zero(page) == 0) {
		out.cboz_block = h.cboz;
	}
	constexpr u64 CBCFE = u64(1) << 6, CBZE = u64(1) << 7;
	const u64 want = (out.cbom_block ? CBCFE : 0) | (out.cboz_block ? CBZE : 0);
	u64 got;
	asm volatile("csrw 0x10a, %1\n\tcsrr %0, 0x10a" : "=r"(got) : "r"(want) : "memory"); // senvcfg
	out.user_clean_flush = (got & CBCFE) != 0;
	out.user_zero = (got & CBZE) != 0;
	if (h.ext.has(boot::Ext::svpbmt)) {
		constexpr u64 PBMT_NC = u64(1) << 61;
		const uptr va = scratch_map(mem::pa_of(p), PTE_KERN_RO | PBMT_NC);
		out.svpbmt = guarded_load(reinterpret_cast<const void*>(va)) == 0;
		scratch_unmap();
	}
	frame_free(p);
	return out;
}

} // namespace kaos::crucible

extern "C" {

[[noreturn]] void trap_user(Core* c, Frame* f)
{
	const Cause cause = decode(f->scause, f->stval, f->pc);
	if (cause.kind == TrapKind::Software || cause.kind == TrapKind::External) {
		intc_dispatch(read_sip()); // LLD-01.4 §4.1; the timer is the core's
	}
	if (cause.kind == TrapKind::Ignore) {
		g_trap_stats.ignored++;
		asm volatile("csrc sip, %0" : : "r"(u64(1) << 13)); // a stray LCOFI
	}
	if (cause.unexpected) {
		g_trap_stats.unexpected++;
	}
	if (g_tap) {
		g_tap(*c, cause, *f);
		panic_frame("the trap tap returned", *f);
	}
	kaos::core::enter<KernelPlatform>(u32(c->index), cause, *f);
	panic_frame("enter returned", *f);
}

void trap_kernel(Core*, Frame* f)
{
	if (!(f->scause & SCAUSE_INTERRUPT)) {
		const bool drop_ufix =
#if KAOS_TRAP_FLAWS
		    g_trap_flaw == 4; // the user-copy records are not honoured
#else
		    false;
#endif
		if (usercopy_cause(f->scause) && !drop_ufix) {
			if (const UfixRecord* r = find_fixup({__ex_table_start, __ex_table_end}, f->pc)) {
				f->x[reg(10)] = f->stval;
				f->x[reg(11)] = usercopy_status(f->scause);
				f->pc = r->landing;
				return;
			}
		}
		if (const UfixRecord* r = find_fixup({__ex_guard_start, __ex_guard_end}, f->pc)) {
			f->x[reg(10)] = f->stval;
			f->x[reg(11)] = guard_status(f->scause);
			f->pc = r->landing;
			return;
		}
	}
	panic_frame("kernel trap", *f);
}

[[noreturn]] void panic_stack_overflow(Core*)
{
	using ull = unsigned long long;
	PanicTrap t;
	asm volatile("csrr %0, sepc\n\tcsrr %1, scause\n\tcsrr %2, stval"
	             : "=r"(t.pc), "=r"(t.scause), "=r"(t.stval));
	panic(PanicReason::KstackOverflow, t, nullptr,
	      "kernel stack overflow sepc=0x%016llx stval=0x%016llx", ull(t.pc), ull(t.stval));
}
}
