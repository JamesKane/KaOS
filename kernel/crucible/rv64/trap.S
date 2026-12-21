/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * Trap entry and exit (LLD-01.2 §4.1, §4.2, §4.4, §4.5). One Direct-mode vector: sscratch holds
 * the core record while the core is in U-mode and 0 in S-mode, so the first instruction tells a
 * user trap from a kernel trap. The user path saves all 31 registers into the thread's frame and
 * calls trap_user on the core's kernel stack; the kernel path saves a frame on the current stack
 * and returns only when trap_kernel applied a fixup.
 *
 * KAOS_TRAP_FLAWS (the flaw image only): the controls of the QEMU trap test, chosen at run time by
 * g_trap_flaw (trap_selftest.cpp).
 */
#include "core_offsets.hpp"
#include "frame.hpp"

#define SAVE(n, base) sd x##n, F_X(n)(base)
#define LOAD(n, base) ld x##n, F_X(n)(base)

	.section .text.trap, "ax", @progbits
	.option	norvc
	.balign	4
	.globl	trap_entry
trap_entry:
	csrrw	t6, sscratch, t6		/* t6 := core (U) or 0 (S); sscratch := interrupted t6 */
	beqz	t6, kernel_trap

user_trap:					/* t6 = core record */
	sd	t5, CORE_SCRATCH(t6)
	ld	t5, CORE_CUR_FRAME(t6)		/* t5 = &thread.frame */
	SAVE(1, t5)
	SAVE(2, t5)
	SAVE(3, t5)
	SAVE(4, t5)
	SAVE(5, t5)
	SAVE(6, t5)
	SAVE(7, t5)
	SAVE(8, t5)
	SAVE(9, t5)
	SAVE(10, t5)
	SAVE(11, t5)
	SAVE(12, t5)
	SAVE(13, t5)
	SAVE(14, t5)
	SAVE(15, t5)
	SAVE(16, t5)
	SAVE(17, t5)
	SAVE(18, t5)
	SAVE(19, t5)
	SAVE(20, t5)
	SAVE(21, t5)
	SAVE(22, t5)
	SAVE(23, t5)
	SAVE(24, t5)
	SAVE(25, t5)
	SAVE(26, t5)
	SAVE(27, t5)
	SAVE(28, t5)
	SAVE(29, t5)
	ld	t0, CORE_SCRATCH(t6)		/* x30 (t5) */
	sd	t0, F_X(30)(t5)
	csrrw	t0, sscratch, zero		/* x31 (t6); sscratch := 0: the core is in S-mode */
	sd	t0, F_X(31)(t5)
	csrr	t0, sepc
	csrr	t1, sstatus
	csrr	t2, stval
	csrr	t3, scause
	sd	t0, F_PC(t5)
	sd	t1, F_SSTATUS(t5)
	sd	t2, F_STVAL(t5)
	sd	t3, F_SCAUSE(t5)
	addi	t4, t3, -SCAUSE_ECALL_U		/* ecall from U? */
	seqz	t4, t4				/* flags := FLAG_SYSCALL if so */
	sd	t4, F_FLAGS(t5)
	beqz	t4, 1f
	addi	t0, t0, ECALL_LEN		/* advance pc past the ecall (§4.3) */
	sd	t0, F_PC(t5)
1:	li	t0, (SSTATUS_FS_MASK | SSTATUS_VS_MASK)
	csrc	sstatus, t0			/* FS := VS := Off in the kernel */
	mv	tp, t6				/* kernel invariant: tp = core */
	ld	sp, CORE_KSTACK_TOP(tp)
	mv	a0, tp
	mv	a1, t5
	tail	trap_user			/* C++, [[noreturn]] */

kernel_trap:					/* t6 = 0; sscratch = interrupted t6; tp = core */
#if KAOS_TRAP_FLAWS
	/* Flaw 5: no stack check, so a trap near the limit is handled as any other. */
	lla	t6, g_trap_flaw
	lw	t6, 0(t6)
	addi	t6, t6, -5
	beqz	t6, 2f
#endif
	ld	t6, CORE_KSTACK_LIMIT(tp)
	sub	t6, sp, t6
	addi	t6, t6, -KFRAME_SIZE
	bltz	t6, kernel_stack_overflow
2:	addi	sp, sp, -KFRAME_SIZE
	SAVE(1, sp)
	SAVE(3, sp)
	SAVE(4, sp)
	SAVE(5, sp)
	SAVE(6, sp)
	SAVE(7, sp)
	SAVE(8, sp)
	SAVE(9, sp)
	SAVE(10, sp)
	SAVE(11, sp)
	SAVE(12, sp)
	SAVE(13, sp)
	SAVE(14, sp)
	SAVE(15, sp)
	SAVE(16, sp)
	SAVE(17, sp)
	SAVE(18, sp)
	SAVE(19, sp)
	SAVE(20, sp)
	SAVE(21, sp)
	SAVE(22, sp)
	SAVE(23, sp)
	SAVE(24, sp)
	SAVE(25, sp)
	SAVE(26, sp)
	SAVE(27, sp)
	SAVE(28, sp)
	SAVE(29, sp)
	SAVE(30, sp)
	csrrw	t0, sscratch, zero		/* x31; sscratch stays 0 */
	sd	t0, F_X(31)(sp)
	addi	t0, sp, KFRAME_SIZE
	sd	t0, F_X(2)(sp)
	csrr	t0, sepc
	csrr	t1, sstatus
	csrr	t2, stval
	csrr	t3, scause
	sd	t0, F_PC(sp)
	sd	t1, F_SSTATUS(sp)
	sd	t2, F_STVAL(sp)
	sd	t3, F_SCAUSE(sp)
	sd	zero, F_FLAGS(sp)
	li	t0, SSTATUS_SUM
	csrc	sstatus, t0			/* no user access while handling */
	mv	a0, tp
	mv	a1, sp
	call	trap_kernel			/* returns only if a fixup applied */
	ld	t0, F_PC(sp)
	csrw	sepc, t0
	ld	t0, F_SSTATUS(sp)		/* SPP = 1, SPIE = 0: sret returns to S with SIE = 0 */
	csrw	sstatus, t0
	LOAD(1, sp)
	LOAD(3, sp)
	LOAD(4, sp)
	LOAD(5, sp)
	LOAD(6, sp)
	LOAD(7, sp)
	LOAD(8, sp)
	LOAD(9, sp)
	LOAD(10, sp)
	LOAD(11, sp)
	LOAD(12, sp)
	LOAD(13, sp)
	LOAD(14, sp)
	LOAD(15, sp)
	LOAD(16, sp)
	LOAD(17, sp)
	LOAD(18, sp)
	LOAD(19, sp)
	LOAD(20, sp)
	LOAD(21, sp)
	LOAD(22, sp)
	LOAD(23, sp)
	LOAD(24, sp)
	LOAD(25, sp)
	LOAD(26, sp)
	LOAD(27, sp)
	LOAD(28, sp)
	LOAD(29, sp)
	LOAD(30, sp)
	LOAD(31, sp)
	LOAD(2, sp)				/* sp last */
	sret

kernel_stack_overflow:
	ld	sp, CORE_EMERGENCY_TOP(tp)
	csrrw	t6, sscratch, zero
	mv	a0, tp
	tail	panic_stack_overflow		/* [[noreturn]]; reads sepc, stval itself */

	/*
	 * The exits (§4.4): a0 = core, a1 = frame, a2 = sstatus composed by exit_to_user.
	 * exit_restart is exit_full: the restart is in pc (§4.6).
	 */
	.balign	4
	.globl	exit_full
exit_full:
	csrw	sscratch, a0			/* the next user trap finds its core */
	ld	t0, F_PC(a1)
	csrw	sepc, t0
	csrw	sstatus, a2			/* SIE stays 0 until sret */
	mv	t6, a1
	LOAD(1, t6)
	LOAD(2, t6)
	LOAD(3, t6)
	LOAD(4, t6)
	LOAD(5, t6)
	LOAD(6, t6)
	LOAD(7, t6)
	LOAD(8, t6)
#if KAOS_TRAP_FLAWS
	/* Flaw 1: s1 (x9) is not restored. */
	lla	t0, g_trap_flaw
	lw	t0, 0(t0)
	addi	t0, t0, -1
	bnez	t0, 5f
	ld	t0, F_X(5)(t6)
	j	3f
5:	ld	t0, F_X(5)(t6)
#endif
	LOAD(9, t6)
3:	LOAD(10, t6)
	LOAD(11, t6)
	LOAD(12, t6)
	LOAD(13, t6)
	LOAD(14, t6)
	LOAD(15, t6)
	LOAD(16, t6)
	LOAD(17, t6)
	LOAD(18, t6)
	LOAD(19, t6)
	LOAD(20, t6)
	LOAD(21, t6)
	LOAD(22, t6)
	LOAD(23, t6)
	LOAD(24, t6)
	LOAD(25, t6)
	LOAD(26, t6)
	LOAD(27, t6)
	LOAD(28, t6)
	LOAD(29, t6)
	LOAD(30, t6)
	LOAD(31, t6)				/* t6 last */
	sret

	.balign	4
	.globl	exit_short
exit_short:
	csrw	sscratch, a0
	ld	t0, F_PC(a1)
	csrw	sepc, t0
	csrw	sstatus, a2
	mv	t6, a1
	ld	sp, F_X(2)(t6)
	ld	gp, F_X(3)(t6)
	ld	tp, F_X(4)(t6)
	ld	a0, F_X(10)(t6)
	ld	a1, F_X(11)(t6)
	ld	a2, F_X(12)(t6)
	ld	a3, F_X(13)(t6)
	ld	a4, F_X(14)(t6)
	li	ra, 0				/* zero what the short frame clobbers: no kernel or */
	li	t0, 0				/* other-domain value may reach user mode */
	li	t1, 0
	li	t2, 0
	li	s0, 0
#if KAOS_TRAP_FLAWS
	/* Flaw 2: s1 keeps the kernel's value. */
	lla	t3, g_trap_flaw
	lw	t3, 0(t3)
	addi	t3, t3, -2
	beqz	t3, 4f
#endif
	li	s1, 0
4:	li	a5, 0
	li	a6, 0
	li	a7, 0
	li	s2, 0
	li	s3, 0
	li	s4, 0
	li	s5, 0
	li	s6, 0
	li	s7, 0
	li	s8, 0
	li	s9, 0
	li	s10, 0
	li	s11, 0
	li	t3, 0
	li	t4, 0
	li	t5, 0
	li	t6, 0
	sret
