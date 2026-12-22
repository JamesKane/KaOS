/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * The call self-test's user program (calls_selftest.cpp): one page, position independent, mapped
 * at UCALLS_CODE.
 */
#include "ucalls_layout.h"

	.section .rodata.ucalls, "a", @progbits
	.option	norvc
	.option	arch, +d
	.balign	4096
	.globl	ucalls_image, uc_cases, uc_exit, uc_spin, uc_yield, uc_read, ucalls_end
ucalls_image:

	/* One case a turn: UCALLS_NEXT has the kernel judge the last and fill UCALLS_IN. */
uc_cases:
	li	a7, UCALLS_NEXT
	ecall
	li	sp, UCALLS_DATA
	.irp	i, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
	fld	f\i, UCALLS_IN + 256 + 8 * \i(sp)
	.endr
	.irp	i, 1,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
	ld	x\i, UCALLS_IN + 8 * \i(sp)
	.endr
	ecall
	.irp	i, 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
	sd	x\i, UCALLS_OUT + 8 * \i(sp)
	.endr
	.irp	i, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
	fsd	f\i, UCALLS_OUT + 256 + 8 * \i(sp)
	.endr
	j	uc_cases

	/* thread_exit(a0 + a1): the entry's two arguments. */
uc_exit:
	add	a0, a0, a1
	li	a7, 12
	ecall
	ebreak

uc_spin:
	j	uc_spin

uc_yield:
	li	a7, 36
	li	a0, 3
	ecall
	j	uc_yield

	/*
	 * a0: a core's load words, a1: how many readings, a2: 1 to skip the sequence (the control).
	 * Between two readings busy_ns grows by no more than since_ns does. UCALLS_READ(bad readings,
	 * different readings, rdtime), then again if it returns.
	 */
uc_read:
	mv	s0, a0
	mv	s1, a1
	mv	s2, a2
1:	li	s3, 0		/* readings */
	li	s4, 0		/* bad */
	li	s5, 0		/* different */
	li	s6, 0		/* the last busy_ns */
	li	s7, 0		/* the last since_ns */
2:	ld	t0, 0(s0)
	fence	r, rw
	andi	t1, t0, 1
	bgtu	t1, s2, 2b	/* odd, and the sequence counts */
	ld	t2, 8(s0)
	ld	t3, 16(s0)
	fence	r, r
	ld	t1, 0(s0)
	beqz	s2, 3f
	mv	t1, t0
3:	bne	t1, t0, 2b
	sub	t4, t2, s6
	sub	t5, t3, s7
	bgeu	t5, t4, 4f
	addi	s4, s4, 1
4:	snez	t5, t5
	add	s5, s5, t5
	mv	s6, t2
	mv	s7, t3
	addi	s3, s3, 1
	bltu	s3, s1, 2b
	mv	a0, s4
	mv	a1, s5
	rdtime	a2
	li	a7, UCALLS_READ
	ecall
	j	1b
ucalls_end:
