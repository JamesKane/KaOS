// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The trap self-test (LLD-01.2 §8 on QEMU): utest.S runs in U-mode as three threads of a domain,
// and every trap it takes is one this file expects, in order: the trap tap gives them here before
// the core. It checks the register round trip through the full and short exits, the fault and
// interrupt causes, FP and vector isolation and save-on-dirty, then the user copies and the trap
// guard, and prints one line; then the threads and the domain end, and every frame and slot they
// took must be back. KAOS_TRAP_FLAWS images take `kaos.flaw=<n>` and `kaos.test=kstack` from the
// command line: the controls.
#include "trap_selftest.hpp"

#include "boot.hpp"
#include "console.hpp"
#include "facts/facts.hpp"
#include "kmem.hpp"
#include "kspace.hpp"
#include "kthreads.hpp"
#include "time.hpp"
#include "trap_kernel.hpp"
#include "utest_layout.h"

#include <kaos/memory/frame.hpp>
#include <libc-min/string.h>

using namespace kaos::crucible;
using namespace kaos::crucible::rv64;

extern "C" {
extern const char utest_image[], utest_end[];
extern const char ua_ecall1[], ua_ecall2[], ua_ecall3[], ua_ebreak[], ua_illegal[], ua_load[],
    ua_store[];
extern const char ua_ecall4[], ua_ecall5[], ua_ecall6[], ua_ecall7[], ua_ecall8[];
extern const char ua_timer1[], ua_spin[], ua_after_spin[], ua_timer2[];
extern const char ub_start[], ub_ecall1[], ub_vec[], ub_ecall2[], uc_start[];
u64 guarded_ebreak();
#if KAOS_TRAP_FLAWS
extern u32 g_trap_flaw;
#endif
}

namespace kaos::crucible {
namespace {

constexpr u64 P(u64 n)
{
	return 0xa5a5000000000000 + n * 0x0101;
}
constexpr u64 Q(u64 n)
{
	return 0x5a5a000000000000 + n * 0x0303;
}
enum { A, B, C };
constexpr u32 C_SWITCHES = 1000;

ThreadSlot* g_threads[3];
u64 g_handles[5]; // the threads', the domain's, the context's
object::CapTable g_table;
u64 g_frames_before;
u32 g_step;
u32 g_timer_phase; // D-41's steps, between g_step 8 and 9
u32 g_timer_early; // times it came before the loop
u64 g_timer_saved[31];
u32 g_c_runs;
u64 g_saves_before;
bool g_has_v;
CacheFacts g_cache;
u64 g_dump[(64 + 32 * 128) / 8];
sv::Space* g_space_p; // the program's
sv::Space g_space2;   // a second for the ASID switch
sv::Gather g_gather;

u64 uva(const char* label)
{
	return UTEST_CODE + u64(reinterpret_cast<uptr>(label) - reinterpret_cast<uptr>(utest_image));
}

[[noreturn]] void fail(const char* what, u64 v)
{
	console::puts("\nKaOS trap: selftest=FAIL ");
	console::puts(what);
	console::puts(" ");
	console::puthex(v);
	console::puts("\n");
	park_forever();
}
void expect(bool ok, const char* what, u64 v)
{
	if (!ok) {
		fail(what, v);
	}
}

Frame& frame(int t)
{
	return KernelThreads::saved(*g_threads[t]).frame;
}
[[noreturn]] void run(Core& c, int t, ExitKind k = ExitKind::Full)
{
	exit_to_user(c, *g_threads[t], k);
}
[[noreturn]] void switch_to(Core& c, int from, int to)
{
	ctx_leave(c, *g_threads[from]);
	run(c, to);
}

void read_dump(u64 bytes)
{
	const CopyResult r = copy_from_user(g_dump, UTEST_DATA, bytes);
	expect(r.status == 0, "dump-copy", r.address);
}

void expect_call(const Cause& cause, const Frame& f, const char* after)
{
	expect(cause.kind == TrapKind::Call, "not-a-call", f.scause);
	expect(f.pc == uva(after) + ECALL_LEN, "call-pc", f.pc);
	expect(f.flags == FLAG_SYSCALL, "call-flags", f.flags);
}
void expect_fault(const Cause& cause, const Frame& f, FaultKind k, const char* at)
{
	expect(cause.kind == TrapKind::Fault && cause.fault == k, "fault-kind", f.scause);
	expect(f.pc == uva(at), "fault-pc", f.pc);
	expect(f.flags == 0, "fault-flags", f.flags);
}

void print_bool(const char* k, bool v)
{
	console::puts(k);
	console::puts(v ? "1" : "0");
}

// LLD-01.5 on the hardware: the tables translate, a second space under its own ASID sees its own
// page at the same address, and an unmap flushed by address faults the next access.
void space_checks()
{
	KernelPhys ph;
	FrameTables al;
	sv::Space& g_space = *g_space_p;
	const sv::Translation t = sv::translate(g_space, ph, UTEST_DATA);
	expect(t.ok && t.level == 0 && (t.pte & PTE_U) && (t.pte & PTE_W) && !(t.pte & PTE_G),
	       "space-translate", t.pte);
	const u32 mark1 = 0x1111'0001, mark2 = 0x2222'0002;
	expect(copy_to_user(UTEST_DATA, &mark1, 4).status == 0, "space-mark", 1);

	expect(space_create(g_space2, 2) == sv::Status::ok, "space2-create", 0);
	const u32 p = frame_alloc(true);
	expect(p != 0, "space2-frame", 0);
	*reinterpret_cast<u32*>(dmap_va(mem::pa_of(p))) = mark2;
	expect(sv::map(g_space2, ph, al, UTEST_DATA, mem::pa_of(p), 4096, sv::ProtR, sv::Attr::Cached,
	               0, false) == sv::Status::ok,
	       "space2-map", 0);
	u32 got = 0;
	g_tlb.switch_to(g_space2);
	expect(user_load_u32(UTEST_DATA, &got).status == 0 && got == mark2, "space2-read", got);
	g_tlb.switch_to(g_space);
	expect(user_load_u32(UTEST_DATA, &got).status == 0 && got == mark1, "space1-read", got);
	expect(g_tlb.flush_mode() || (g_space.asid & 0xFFFF) != (g_space2.asid & 0xFFFF),
	       "asid-distinct", g_space2.asid);

	const u64 leaves = g_space.leaves;
	const sv::StepResult r = sv::unmap(g_space, ph, al, UTEST_DATA, u64{2} * 4096, g_gather);
	expect(r.st == sv::Status::ok && r.next == UTEST_DATA + 2 * 4096 && g_gather.n == 2 &&
	           !g_gather.all,
	       "unmap", g_gather.n);
	expect(g_space.leaves == leaves - 2 && g_gather.n_leaf_frames == 2, "unmap-leaves",
	       g_space.leaves);
	g_tlb.finish(g_gather, al, g_space.domain, [](u64 e) { frame_free(u32(e >> 12)); });
	const CopyResult f = user_load_u32(UTEST_DATA, &got);
	expect(f.status == 1 && f.address == UTEST_DATA, "unmap-fault", f.status);

	console::puts("KaOS space: asid_bits=");
	console::puthex(g_tlb.asid_bits());
	console::puts(g_tlb.flush_mode() ? " mode=flush" : " mode=asid");
	console::puts(" asid=");
	console::puthex(g_space.asid);
	console::puts(" asid2=");
	console::puthex(g_space2.asid);
	console::puts(" tables=");
	console::puthex(g_space.tables);
	console::puts(" switch=ok unmap=ok\n");
}

void create(object::Status s, const char* what)
{
	expect(s == object::Status::ok, what, u64(s));
}
object::ObjectHeader& named(u64 h)
{
	ObjectKernel::Pinned p;
	create(g_objects.lookup(g_table, h, 0, 0, p), "lookup");
	return *p.obj; // its handle, or itself, keeps it
}

// A domain, a context and the three threads.
void make_threads()
{
	constexpr u32 rights = object::kRightDestroy | object::kRightManage;
	frame_cache_drain();
	g_frames_before = frames_free();
	create(object::table_init<KernelObjectWorld>(g_table), "table");
	create(KernelThreads::domain_create(0, 0, rights, g_table, core_koids(), g_handles[3]),
	       "domain-create");
	kaos_sched_config cfg{};
	cfg.kind = KAOS_SCHED_TIMESHARE;
	cfg.priority = 37;
	u64 quantum = 0;
	expect(core::sched::check_config(cfg, false, quantum) == KAOS_OK, "sched-config", 0);
	const auto init = [&](object::ObjectHeader& o) {
		core::sched::context_init(core::sched::context_of(o), cfg, quantum, 0, 0);
	};
	create(g_objects.create(u8(object::Kind::sched_context), 0, init, rights, g_table, core_koids(),
	                        g_handles[4]),
	       "sched-create");
	core::object::DomainSlot& d = core::object::domain_of(named(g_handles[3]));
	const core::sched::ThreadEntry entries[3] = {
	    {.pc = UTEST_CODE, .sp = UTEST_STACK_A},
	    {.pc = uva(ub_start), .sp = UTEST_STACK_B, .arg0 = UTEST_DATA},
	    {.pc = uva(uc_start), .sp = UTEST_STACK_C},
	};
	for (u32 i = 0; i < 3; i++) {
		create(KernelThreads::thread_create(d, core::sched::context_of(named(g_handles[4])),
		                                    entries[i], rights, g_table, g_handles[i]),
		       "thread-create");
		g_threads[i] = &core::sched::thread_of(named(g_handles[i]));
	}
	g_space_p = &d.space;
}

// They exit, their handles close, and what they took is back.
void end_threads()
{
	Core& c = this_core();
	ctx_leave(c, *KernelPlatform::current(0));
	c.current = 0;
	space_destroy(g_space2, [](u64 e) { frame_free(u32(e >> 12)); });
	for (ThreadSlot* t : g_threads) {
		KernelThreads::thread_exited(*t);
	}
	for (const u64 h : g_handles) {
		create(g_objects.cap_close(g_table, h, false), "close");
	}
	u32 steps = 0;
	while (g_objects.reclaim_run_one(u32(c.index)) ||
	       KernelSched::Reap::run_one(u32(c.index), KernelSched::kill)) {
		steps++;
	}
	object::table_release<KernelObjectWorld>(g_table);
	frame_cache_drain();
	const u64 now = frames_free();
	console::printf("KaOS threads: created=3 exited=3 reclaim=%u frames=%s\n", steps,
	                now == g_frames_before ? "ok" : "LOST");
	expect(now == g_frames_before, "frames-lost", g_frames_before - now);
}

// The kernel side, after the threads: user copies (§4.7) and the trap guard (LLD-01.3 §4.7).
[[noreturn]] void finish()
{
	u8 buf[32];
	const u64 size = u64(reinterpret_cast<uptr>(utest_end) - reinterpret_cast<uptr>(utest_image));
	CopyResult r = copy_from_user(buf, UTEST_CODE + 4096 - 8, 16); // across the code pages
	expect(r.status == 0, "copy-across", r.address);
	for (u64 i = 0; i < 16; i++) {
		const u64 at = 4096 - 8 + i;
		expect(buf[i] == (at < size ? u8(utest_image[at]) : 0), "copy-bytes", i);
	}
	r = copy_from_user(buf, UTEST_MAPPED_END - 8, 16);
	expect(r.status == 1 && r.address == UTEST_UNMAPPED, "copy-unmapped", r.status);
	r = copy_to_user(UTEST_CODE, buf, 8);
	expect(r.status == 3 && r.address == UTEST_CODE, "copy-to-readonly", r.status);
	const u32 word = 0xfeedf00d;
	r = copy_to_user(UTEST_DATA + 200, &word, 4);
	expect(r.status == 0, "copy-to", r.address);
	u32 got = 0;
	r = user_load_u32(UTEST_DATA + 200, &got);
	expect(r.status == 0 && got == word, "load-u32", got);
	r = user_zero(UTEST_DATA + 3, 300);
	expect(r.status == 0, "zero", r.address);
	r = user_load_u32(UTEST_DATA + 200, &got);
	expect(r.status == 0 && got == 0, "zero-word", got);
	r = user_load_u32(UTEST_UNMAPPED, &got);
	expect(r.status == 1 && r.address == UTEST_UNMAPPED, "load-u32-unmapped", r.status);
	expect(user_range_ok(UTEST_DATA, 8) && !user_range_ok(layout::KERNEL_LINK_BASE, 8) &&
	           !user_range_ok(~u64(0) - 4, 8) && !user_range_ok(0, 8),
	       "validation", 0);
	expect(guarded_ebreak() == (1u | (3u << 8)), "guard", 0);
	space_checks();

	console::puts("KaOS trap: user=ok fp=ok vec=");
	console::puts(g_has_v ? "ok" : "none");
	console::puts(" copy=ok guard=ok vlenb=");
	console::puthex(g_vlenb);
	console::puts(" cbom=");
	console::puthex(g_cache.cbom_block);
	console::puts(" cboz=");
	console::puthex(g_cache.cboz_block);
	print_bool(" ucbo=", g_cache.user_clean_flush);
	print_bool("", g_cache.user_zero);
	print_bool(" svpbmt=", g_cache.svpbmt);
	console::puts(" selftest=ok\n");
	end_threads();
	set_trap_tap(nullptr);
	boot_finish();
}

// D-41: the timer among the round trip's trap kinds. 1: at ua_timer1, arm the compare 5 ms
// ahead. 2: the interrupt arrives in the spin with every register as the program set it; take
// it and resume past the loop. An emulator that stood still for 5 ms takes it before the loop: arm
// it again. 3: the dump after that full exit matches; restore the registers the program had before,
// for the steps that follow.
[[noreturn]] void timer_step(Core& c, const Cause& cause, Frame& f)
{
	switch (g_timer_phase) {
	case 1:
		expect_call(cause, f, ua_timer1);
		for (u64 n = 1; n < 32; n++) {
			g_timer_saved[n - 1] = f.x[n - 1];
		}
		core_clock().arm(core_clock().now() + 5'000'000);
		g_timer_phase = 2;
		run(c, A);
	case 2:
		expect(cause.kind == TrapKind::Timer, "timer", f.scause);
		if (f.pc > uva(ua_timer1) && f.pc < uva(ua_spin) && g_timer_early < 10) {
			g_timer_early++;
			expect(core_clock().take(), "timer-due", core_clock().now());
			core_clock().arm(core_clock().now() + 5'000'000);
			run(c, A);
		}
		expect(f.pc == uva(ua_spin) && f.flags == 0, "timer-pc", f.pc);
		for (u64 n = 1; n < 32; n++) {
			expect(f.x[n - 1] == P(n), "timer-frame-x", n);
		}
#if KAOS_TRAP_FLAWS
		if (g_trap_flaw != 8) // flaw 8: the timer is not taken, so it fires again at once
#endif
		{
			expect(core_clock().take(), "timer-due", core_clock().now());
		}
		f.pc = uva(ua_after_spin);
		f.x[reg(10)] = UTEST_DATA;
		g_timer_phase = 3;
		run(c, A);
	default:
		expect_call(cause, f, ua_timer2);
		read_dump(u64{31} * 8);
		for (u64 n = 1; n < 32; n++) {
			expect(g_dump[n - 1] == (n == 10 ? UTEST_DATA : P(n)), "timer-exit-x", n);
		}
		for (u64 n = 1; n < 32; n++) {
			f.x[n - 1] = g_timer_saved[n - 1];
		}
		g_timer_phase = 0;
		run(c, A);
	}
}

void enter(Core& c, const Cause& cause, Frame& f)
{
	// With an IMSIC the other cores' last interrupts of the self-tests before may come late. It has
	// been dispatched, and is no step of this one.
	if (cause.kind == TrapKind::External) {
		exit_to_user(c, *KernelPlatform::current(0), ExitKind::Full);
	}
	if (g_timer_phase != 0) {
		timer_step(c, cause, f);
	}
	switch (g_step++) {
	case 0: // every register as the program set it; answer with Q(n) and the dump address
		expect_call(cause, f, ua_ecall1);
		for (u64 n = 1; n < 32; n++) {
			expect(f.x[n - 1] == P(n), "frame-x", n);
		}
		for (u64 n = 1; n < 32; n++) {
			f.x[n - 1] = Q(n);
		}
		f.x[reg(10)] = UTEST_DATA;
		run(c, A);
	case 1: // after the full exit
		expect_call(cause, f, ua_ecall2);
		read_dump(u64{31} * 8);
		for (u64 n = 1; n < 32; n++) {
			expect(g_dump[n - 1] == (n == 10 ? UTEST_DATA : Q(n)), "full-exit-x", n);
		}
		run(c, A, ExitKind::Short);
	case 2: { // after the short exit: sp, gp, tp, a0-a4 restored, the rest zero
		expect_call(cause, f, ua_ecall3);
		read_dump(u64{31} * 8);
		for (u64 n = 1; n < 32; n++) {
			const u64 want = n == 10                                      ? UTEST_DATA
			                 : (n >= 2 && n <= 4) || (n >= 11 && n <= 14) ? Q(n)
			                                                              : 0;
			expect(g_dump[n - 1] == want, "short-exit-x", n);
		}
		run(c, A);
	}
	case 3:
		expect_fault(cause, f, FaultKind::Breakpoint, ua_ebreak);
		f.pc += 4;
		run(c, A);
	case 4:
		expect_fault(cause, f, FaultKind::Illegal, ua_illegal);
		f.pc += 4;
		run(c, A);
	case 5:
		expect_fault(cause, f, FaultKind::Unmapped, ua_load);
		expect(cause.translation && cause.access == Access::Read && cause.address == UTEST_UNMAPPED,
		       "load-fault", cause.address);
		f.pc += 4;
		run(c, A);
	case 6:
		expect_fault(cause, f, FaultKind::Unmapped, ua_store);
		expect(cause.translation && cause.access == Access::Write && cause.address == UTEST_CODE,
		       "store-fault", cause.address);
		f.pc += 4;
		run(c, A);
	case 7: // raise SSIP: the interrupt is taken before the next instruction
		expect_call(cause, f, ua_ecall4);
		asm volatile("csrs sip, %0" : : "r"(u64(1) << 1)); // SSIE is on (intc_init_core)
		run(c, A);
	case 8:
		expect(cause.kind == TrapKind::Software, "software", f.scause);
		expect(f.pc == uva(ua_ecall4) + ECALL_LEN && f.flags == 0, "software-pc", f.pc);
		g_timer_phase = 1;
		run(c, A);
	case 9: // A's FP state is Dirty; B starts Initial
		expect_call(cause, f, ua_ecall5);
		expect(field_fs(f.sstatus) == XState::Dirty, "fp-dirty", f.sstatus);
		switch_to(c, A, B);
	case 10: // B read zeros; A's state comes back
		expect_call(cause, f, ub_ecall1);
		read_dump(u64{33} * 8);
		for (u32 i = 0; i < 33; i++) {
			expect(g_dump[i] == 0, "fp-initial-f", i);
		}
		frame(A).x[reg(10)] = UTEST_DATA;
		switch_to(c, B, A);
	case 11: // A's FP state as it left it; then C, which never uses FP
		expect_call(cause, f, ua_ecall6);
		read_dump(u64{33} * 8);
		for (u32 i = 0; i < 32; i++) {
			expect(g_dump[i] == 0x3ff0000000000000 + i, "fp-restore-f", i);
		}
		expect(g_dump[32] == 0x65, "fp-restore-fcsr", g_dump[32]);
		ctx_leave(c, *g_threads[A]);
		g_saves_before = g_trap_stats.fp_saves + g_trap_stats.vec_saves;
		run(c, C);
	case 12: // save-on-dirty: C switched out and in again costs no save
		expect(cause.kind == TrapKind::Call && f.pc == uva(uc_start) + ECALL_LEN, "c-call", f.pc);
		ctx_leave(c, *g_threads[C]);
		if (++g_c_runs < C_SWITCHES) {
			g_step--;
			run(c, C);
		}
		expect(g_trap_stats.fp_saves + g_trap_stats.vec_saves == g_saves_before, "save-on-dirty",
		       g_trap_stats.fp_saves + g_trap_stats.vec_saves - g_saves_before);
		if (!g_has_v) {
			finish();
		}
		frame(A).x[reg(10)] = UTEST_DATA;
		switch_to(c, C, A);
	case 13: // A's vector state is Dirty; B, still vector-Initial, reads it
		expect_call(cause, f, ua_ecall7);
		expect(field_vs(f.sstatus) == XState::Dirty, "vec-dirty", f.sstatus);
		frame_init_entry(frame(B), uva(ub_vec), UTEST_STACK_B, UTEST_DATA, 0, 0, 0);
		switch_to(c, A, B);
	case 14: {
		expect_call(cause, f, ub_ecall2);
		read_dump(64 + 32 * g_vlenb);
		expect(g_dump[0] == 0, "vec-initial-vl", g_dump[0]);
		expect(g_dump[1] >> 63, "vec-initial-vill", g_dump[1]);
		expect(g_dump[2] == 0 && g_dump[3] == 0, "vec-initial-csrs", g_dump[3]);
		for (u64 i = 0; i < 4 * g_vlenb; i++) {
			expect(g_dump[8 + i] == 0, "vec-initial-v", i);
		}
		frame(A).x[reg(10)] = UTEST_DATA;
		switch_to(c, B, A);
	}
	case 15: {
		expect_call(cause, f, ua_ecall8);
		read_dump(64 + 32 * g_vlenb);
		expect(g_dump[0] == 3, "vec-restore-vl", g_dump[0]);
		expect(g_dump[1] == 0xd0, "vec-restore-vtype", g_dump[1]);
		expect(g_dump[2] == 0 && g_dump[3] == 4, "vec-restore-vcsr", g_dump[3]);
		const auto* v = reinterpret_cast<const u8*>(&g_dump[8]);
		for (u64 i = 0; i < 32 * g_vlenb; i++) {
			expect(v[i] == 0x11 * (1 + i / (8 * g_vlenb)), "vec-restore-v", i);
		}
		finish();
	}
	default:
		fail("unexpected-trap", f.scause);
	}
}

void enter_upcall(Core& c, const Cause& cause, Frame& f)
{
	enter(c, cause, f);
}

[[maybe_unused]] bool cmdline_has(const boot::BootFacts& f, const char* s)
{
	const u64 n = strlen(s);
	for (u64 i = 0; i + n <= f.cmdline_len; i++) {
		if (memcmp(f.cmdline + i, s, n) == 0 && (i == 0 || f.cmdline[i - 1] == ' ')) {
			return true;
		}
	}
	return false;
}

} // namespace

[[noreturn]] void trap_selftest(Core& c, const boot::BootFacts& facts, const CacheFacts& cache)
{
	g_cache = cache;
	g_has_v = g_vlenb != 0;
#if KAOS_TRAP_FLAWS
	for (u32 n = 1; n <= 9; n++) {
		char opt[] = "kaos.flaw=0";
		opt[10] = char('0' + n);
		if (cmdline_has(facts, opt)) {
			g_trap_flaw = n;
		}
	}
	if (cmdline_has(facts, "kaos.test=kstack")) {
		// A kernel trap with the stack 64 bytes above its limit: the entry's check catches it.
		const u64 near = c.kstack_limit + 64;
		asm volatile("mv sp, %0\n\tebreak" : : "r"(near) : "memory");
		__builtin_unreachable();
	}
#else
	(void)facts;
#endif

	// The program's pages: code (copied), data, three stacks.
	const u64 size = u64(reinterpret_cast<uptr>(utest_end) - reinterpret_cast<uptr>(utest_image));
	if (size > u64{UTEST_CODE_PAGES} * 4096) {
		fail("utest-size", size);
	}
	struct Region {
		u64 va, pages;
		u8 prot;
	} const regions[] = {
	    {UTEST_CODE, UTEST_CODE_PAGES, sv::ProtR | sv::ProtX},
	    {UTEST_DATA, (UTEST_MAPPED_END - UTEST_DATA) / 4096, sv::ProtR | sv::ProtW},
	};
	make_threads();
	sv::Space& g_space = *g_space_p;
	KernelPhys ph;
	FrameTables al;
	for (const Region& r : regions) {
		for (u64 i = 0; i < r.pages; i++) {
			const u32 p = frame_alloc(true);
			if (p == 0) {
				fail("utest-frames", i);
			}
			if (r.va == UTEST_CODE) {
				const u64 off = i * 4096;
				if (off < size) {
					memcpy(reinterpret_cast<void*>(dmap_va(mem::pa_of(p))), utest_image + off,
					       size - off < 4096 ? size - off : 4096);
				}
			}
			if (sv::map(g_space, ph, al, r.va + i * 4096, mem::pa_of(p), 4096, r.prot,
			            sv::Attr::Cached, 0, false) != sv::Status::ok) {
				fail("utest-map", r.va + i * 4096);
			}
		}
	}
	set_trap_tap(enter_upcall);
	run(c, A);
}

} // namespace kaos::crucible
