// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Handlers of faults (LLD-10.2 §4.5): the fault thread, which decides, and the trampoline, on
// which the faulting thread builds its own frame. The fault thread touches its stack, the table of
// threads and their records, and nothing that could fault.
#include "../thread/priority.hpp"
#include "signal.hpp"

#include <kaos/abi/ipc.h>
#include <kaos/crash.h>
#include <stddef.h>

using namespace kaos::root;

#define KAOS_SIGRETURN_MAGIC 0x4B53494752455431 /* "KSIGRET1", in a7 at the way back's ebreak */

// The frame below the faulting `sp`: a siginfo_t, a ucontext_t, and what the vector unit has.
static_assert(sizeof(siginfo_t) == 64 && offsetof(siginfo_t, si_addr) == 32 &&
              offsetof(siginfo_t, si_syndrome) == 48);
static_assert(sizeof(ucontext_t) == 848 && offsetof(ucontext_t, uc_mcontext) == 48 &&
              offsetof(mcontext_t, __fpregs) == 256 && offsetof(mcontext_t, __vec_present) == 784 &&
              sizeof(__kaos_vector) == 48);
static_assert(offsetof(FaultRecord, tcb) == 0 && offsetof(FaultRecord, vlenb) == 8);

extern "C" [[noreturn]] void kaos_root_fault_entry();

__asm__(R"(
	.pushsection .text.kaos_root_fault_entry, "ax", @progbits
	.globl kaos_root_fault_entry
	.hidden kaos_root_fault_entry
	.type kaos_root_fault_entry, @function
	.p2align 2
kaos_root_fault_entry:                 # a0: the record; sp: free below, on 16
	.cfi_startproc
	.cfi_undefined ra
	ld tp, 0(a0)                       # the program may have broken it
	ld t0, 8(a0)
	slli t2, t0, 5
	beqz t0, 1f
	addi t2, t2, 48
1:	sub sp, sp, t2
	addi sp, sp, -912
	.irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
	fsd f\n, (368 + 8 * \n)(sp)
	.endr
	frcsr t1
	sw t1, 624(sp)
	beqz t0, 2f
	.option push
	.option arch, +v
	csrr t1, vstart
	sd t1, 912(sp)
	csrr t1, vcsr
	sd t1, 920(sp)
	csrr t1, vl
	sd t1, 928(sp)
	csrr t1, vtype
	sd t1, 936(sp)
	sd t0, 944(sp)
	csrw vstart, zero
	addi t3, sp, 960
	slli t1, t0, 3
	vs8r.v v0, (t3)
	add t3, t3, t1
	vs8r.v v8, (t3)
	add t3, t3, t1
	vs8r.v v16, (t3)
	add t3, t3, t1
	vs8r.v v24, (t3)
	.option pop
2:	mv s0, a0
	mv a1, sp
	addi a2, sp, 64
	call kaos_root_fault_handle
	ld t0, 8(s0)
	beqz t0, 3f
	.option push
	.option arch, +v
	addi t3, sp, 960
	slli t1, t0, 3
	vl8re8.v v0, (t3)
	add t3, t3, t1
	vl8re8.v v8, (t3)
	add t3, t3, t1
	vl8re8.v v16, (t3)
	add t3, t3, t1
	vl8re8.v v24, (t3)
	ld t1, 928(sp)
	ld t2, 936(sp)
	vsetvl zero, t1, t2
	ld t1, 920(sp)
	csrw vcsr, t1
	ld t1, 912(sp)
	csrw vstart, t1
	.option pop
3:	.irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
	fld f\n, (368 + 8 * \n)(sp)
	.endr
	lw t1, 624(sp)
	fscsr t1
	mv a0, s0
	li a7, 0x4B53494752455431
	ebreak                             # the fault thread writes every register and resumes
4:	j 4b
	.cfi_endproc
	.size kaos_root_fault_entry, . - kaos_root_fault_entry
	.popsection
)");

namespace {

constexpr size_t kStack = size_t{32} * 1024; // no program code runs on it

constinit Lock g_lock;
constinit bool g_made = false;
constinit kaos_handle_t g_endpoint = 0, g_badge = 0;
constinit uint64_t g_vlenb = 0;

struct Signal {
	int number, code;
};
Signal signal_of(uint64_t kind)
{
	switch (kind) {
	case KAOS_FAULT_UNMAPPED:
		return {.number = SIGSEGV, .code = SEGV_MAPERR};
	case KAOS_FAULT_PERMISSION:
		return {.number = SIGSEGV, .code = SEGV_ACCERR};
	case KAOS_FAULT_BUS:
		return {.number = SIGBUS, .code = BUS_ADRERR};
	case KAOS_FAULT_MISALIGNED:
		return {.number = SIGBUS, .code = BUS_ADRALN};
	case KAOS_FAULT_BREAKPOINT:
		return {.number = SIGTRAP, .code = TRAP_BRKPT};
	default:
		return {.number = SIGILL, .code = ILL_ILLOPC};
	}
}

bool registers(uint64_t op, const Thread& t, kaos_regs& r)
{
	return call(KAOS_SYS_DEBUG, op, t.handle, to_word(&r)).status == KAOS_OK;
}

struct Verdict {
	uint64_t tag = KAOS_VERDICT_RESUME;
	uint64_t pc = 0, sp = 0, a0 = 0;
};

// The fault goes to debug_server, as if nobody had been here: the thread faults again.
Verdict pass_on(Thread* t)
{
	if (t != nullptr && __atomic_load_n(&t->fault.entering, __ATOMIC_ACQUIRE) != 0) {
#ifndef KAOS_ROOT_FLAW_SECOND_FAULT
		(void)registers(KAOS_DEBUG_OP_REGS_SET, *t, t->fault.regs); // the first fault, not ours
#endif
	}
	faults_leave();
	return {};
}

Verdict decide(const uint64_t (&words)[KAOS_KMSG_FAULT_WORDS])
{
	Thread* const t = find_thread(words[KAOS_FAULT_W_KOID]);
	if (t == nullptr) {
		return pass_on(nullptr);
	}
	FaultRecord& f = t->fault;
	const uint64_t kind = words[KAOS_FAULT_W_KIND];
	if (__atomic_load_n(&f.entering, __ATOMIC_ACQUIRE) != 0) {
		return pass_on(t); // while it built its frame: a stack that is full
	}
	kaos_regs now{};
	if (!registers(KAOS_DEBUG_OP_REGS_GET, *t, now)) {
		return pass_on(t);
	}
	const uint64_t a0 = now.x[9], a7 = now.x[16], sp = now.x[1];
	if (kind == KAOS_FAULT_BREAKPOINT && a7 == KAOS_SIGRETURN_MAGIC && a0 == to_word(&f)) {
		return registers(KAOS_DEBUG_OP_REGS_SET, *t, f.regs) ? Verdict{} : pass_on(t);
	}
	const Signal s = signal_of(kind);
	const Disposition* const d = action_of(s.number);
	if (!d->is_handler() || (t->signal_mask & bit_of(s.number)) != 0 ||
	    (kind == KAOS_FAULT_BREAKPOINT && (a7 == KAOS_ABORT_MAGIC || a7 == KAOS_DEBUGGER_MAGIC))) {
		return pass_on(t);
	}
	f.regs = now;
	__builtin_memcpy(f.words, words, sizeof f.words);
	f.disposition = d;
	f.signal = s.number;
	f.code = s.code;
	f.tcb = tcb_of(t)->self;
	f.vlenb = g_vlenb;
	__atomic_store_n(&f.entering, 1, __ATOMIC_RELEASE);
	const stack_t& other = t->alternate_stack;
	const uint64_t base = to_word(other.ss_sp);
	const bool change = (d->flags & SA_ONSTACK) != 0 && base != 0 && sp - base >= other.ss_size;
	return {.tag = KAOS_VERDICT_RESUME_AT,
	        .pc = reinterpret_cast<uint64_t>(kaos_root_fault_entry),
	        .sp = (change ? base + other.ss_size : sp) / 16 * 16,
	        .a0 = to_word(&f)};
}

void* fault_thread(void*)
{
	auto* const page = static_cast<volatile uint64_t*>(kaos_this_tcb()->msg_page);
	for (;;) {
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_RECV, g_endpoint, 0, 0, 0, 0);
		if (r.status != KAOS_OK) {
			continue;
		}
		uint64_t words[KAOS_KMSG_FAULT_WORDS];
		for (uint32_t i = 0; i < KAOS_KMSG_FAULT_WORDS; i++) {
			words[i] = page[i];
		}
		const Verdict v = decide(words);
		page[0] = v.pc;
		page[1] = v.sp;
		page[2] = v.a0;
		(void)call(KAOS_SYS_IPC_REPLY, r.r4, v.tag,
		           kaos_meta(v.tag == KAOS_VERDICT_RESUME_AT ? 3 : 0, 0));
	}
}

} // namespace

// The second half of the way to the handler, on the faulting thread. What the trampoline has
// saved is in the context already.
extern "C" void kaos_root_fault_handle(FaultRecord* f, siginfo_t* info, ucontext_t* context)
{
	Thread* const t = self();
	const Disposition& d = *f->disposition;
	const int n = f->signal;
	*info = {};
	info->si_signo = n;
	info->si_code = f->code;
	info->si_uid = 1000;
	info->si_addr = reinterpret_cast<void*>(
	    n == SIGILL || n == SIGTRAP ? f->regs.pc : f->words[KAOS_FAULT_W_ADDRESS]);
	info->si_syndrome = f->words[KAOS_FAULT_W_SYNDROME0];
	context->uc_flags = f->vlenb != 0 ? 1 : 0;
	context->uc_link = nullptr;
	context->uc_stack = t->alternate_stack;
	context->uc_sigmask.__signals[0] = t->signal_mask;
	context->uc_mcontext.__vec_present = f->vlenb != 0 ? 1 : 0;
	auto& regs = context->uc_mcontext.__gregs;
	regs[0] = f->regs.pc;
	for (uint32_t i = 0; i < 31; i++) {
		regs[i + 1] = f->regs.x[i];
	}
	set_mask(t->signal_mask | d.mask | ((d.flags & SA_NODEFER) != 0 ? 0 : bit_of(n)));
#ifndef KAOS_ROOT_FLAW_ENTERING_STAYS
	__atomic_store_n(&f->entering, 0, __ATOMIC_RELEASE); // from here on it is another fault
#endif
	if ((d.flags & SA_RESETHAND) != 0) {
		(void)signal(n, SIG_DFL);
	}
	call_handler(d, n, *info, *context);
	set_mask(context->uc_sigmask.__signals[0]);
	f->regs.pc = regs[0];
	for (uint32_t i = 0; i < 31; i++) {
#ifdef KAOS_ROOT_FLAW_THIRTY_REGISTERS
		if (i == 27) { // x28, t3
			f->regs.x[i] = 0;
			continue;
		}
#endif
		f->regs.x[i] = regs[i + 1];
	}
}

bool kaos::root::faults_ensure()
{
	const Hold l(g_lock);
	if (!g_made) {
		if (g_endpoint == 0) {
			g_endpoint = call(KAOS_SYS_ENDPOINT_CREATE, 0).r1;
		}
		if (g_badge == 0 && g_endpoint != 0) {
			g_badge = call(KAOS_SYS_BADGE_MINT, g_endpoint, 1).r1;
		}
		if ((g_team.support->isa_common & KAOS_ISA_V) != 0) {
			__asm__(".option push\n.option arch, +v\ncsrr %0, vlenb\n.option pop" : "=r"(g_vlenb));
		}
		if (g_badge == 0 || !start_helper(fault_thread, "faults", kStack, priority::kMostFixed)) {
			return false;
		}
		g_made = true;
	}
	return call(KAOS_SYS_FAULT_BIND, g_team.domain, g_badge).status == KAOS_OK;
}

void kaos::root::faults_leave()
{
	(void)call(KAOS_SYS_FAULT_BIND, g_team.domain, g_team.startup.slot(KAOS_SLOT_DEBUG));
}
