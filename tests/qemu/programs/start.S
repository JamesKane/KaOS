/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * A P1 program's entry (LLD-02.1 §4.8): a0 = kaos_start_info, a1 = the support page, sp = the top
 * of the stack, every other register zero, which is what a2 of p1_main tells it. Then the
 * instructions the tests expect to fault, each the body of a thread: it leaves with 1 if the
 * instruction did not.
 */
#define THREAD_EXIT 12 /* KAOS_SYS_THREAD_EXIT, which is an enum: init.cpp compares them */

	.text
	.globl	_start
_start:
	or	a2, a2, ra
	.irp	r, gp, tp, t0, t1, t2, s0, s1, a3, a4, a5, a6, a7, s2, s3, s4, s5, s6, s7, s8, s9, s10, s11, t3, t4, t5, t6
	or	a2, a2, \r
	.endr
	call	p1_main
	unimp

	.option	arch, +zicbom, +zicboz
	.macro	ATTEMPT name, insn:vararg
	.balign	4
	.globl	\name
\name:
	\insn
	li	a0, 1
	li	a7, THREAD_EXIT
	ecall
	unimp
	.endm

	ATTEMPT	try_clean, cbo.clean (a0)
	ATTEMPT	try_flush, cbo.flush (a0)
	ATTEMPT	try_inval, cbo.inval (a0)
	ATTEMPT	try_zero, cbo.zero (a0)
	ATTEMPT	try_store, sd zero, 0(a0)
	ATTEMPT	try_load, ld a1, 0(a0)
	ATTEMPT	try_jump, jalr a0

	.balign	4
	.globl	call_with_regs
call_with_regs:
	addi	sp, sp, -512
	.irp	n, 1, 3, 4, 8, 9, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27
	sd	x\n, 8 * \n(sp)
	.endr
	.irp	n, 8, 9, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27
	fsd	f\n, 256 + 8 * \n(sp)
	.endr
	sd	a0, 0(sp)
	mv	t6, a0
	.irp	n, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31
	li	t0, 0x200 + \n
	fmv.d.x	f\n, t0
	.endr
	.irp	n, 10, 11, 12, 13, 14, 17
	ld	x\n, 8 * \n(t6)
	.endr
	.irp	n, 1, 3, 4, 5, 6, 7, 8, 9, 15, 16, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31
	li	x\n, 0x100 + \n
	.endr
	ecall
	addi	sp, sp, -16
	sd	t6, 8(sp)
	ld	t6, 16(sp)
	.irp	n, 1, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30
	sd	x\n, 8 * \n(t6)
	.endr
	ld	t0, 8(sp)
	sd	t0, 8 * 31(t6)
	addi	sp, sp, 16
	.irp	n, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31
	fsd	f\n, 256 + 8 * \n(t6)
	.endr
	.irp	n, 1, 3, 4, 8, 9, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27
	ld	x\n, 8 * \n(sp)
	.endr
	.irp	n, 8, 9, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27
	fld	f\n, 256 + 8 * \n(sp)
	.endr
	addi	sp, sp, 512
	ret

	/* Position independent: run from another mapping of this file. */
	.balign	4
	.globl	leaf
leaf:
	auipc	a1, 0
	add	a0, a0, a1
	ret
