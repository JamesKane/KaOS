/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * The trap self-test's user program (LLD-01.2 §8; driven by trap_selftest.cpp). Read-only data in
 * the image, copied to user frames at UTEST_CODE; position independent. Three threads share it:
 * A (ua_*), B (ub_*) and C (uc_*). Every trap is one the kernel expects, in order: the kernel
 * checks the frame at each one and reads the dumps the program writes at a0.
 */
#include "utest_layout.h"

#define P(n) (0xa5a5000000000000 + (n) * 0x0101)
#define FILL(n) li x##n, P(n)
#define DUMP(n) sd x##n, (8 * ((n) - 1))(a0)
#define FPA(n) fmv.d.x f##n, t0; addi t0, t0, 1
#define FSD(n) fsd f##n, (8 * (n))(a0)

	.section .rodata.utest, "a", @progbits
	.option	norvc
	.option	arch, +d, +v
	.balign	4096
	.globl	utest_image
utest_image:

	/* 1. Every register a pattern; the kernel checks the frame and answers with Q(n), a0 = dump. */
	.globl	ua_ecall1
ua_start:
	FILL(1); FILL(2); FILL(3); FILL(4); FILL(5); FILL(6); FILL(7); FILL(8)
	FILL(9); FILL(10); FILL(11); FILL(12); FILL(13); FILL(14); FILL(15); FILL(16)
	FILL(17); FILL(18); FILL(19); FILL(20); FILL(21); FILL(22); FILL(23); FILL(24)
	FILL(25); FILL(26); FILL(27); FILL(28); FILL(29); FILL(30); FILL(31)
ua_ecall1:
	ecall

	/* 2. After the full exit: every register to the dump. Then 3. the same after the short exit. */
	.globl	ua_ecall2, ua_ecall3
	DUMP(1); DUMP(2); DUMP(3); DUMP(4); DUMP(5); DUMP(6); DUMP(7); DUMP(8)
	DUMP(9); DUMP(10); DUMP(11); DUMP(12); DUMP(13); DUMP(14); DUMP(15); DUMP(16)
	DUMP(17); DUMP(18); DUMP(19); DUMP(20); DUMP(21); DUMP(22); DUMP(23); DUMP(24)
	DUMP(25); DUMP(26); DUMP(27); DUMP(28); DUMP(29); DUMP(30); DUMP(31)
ua_ecall2:
	ecall
	DUMP(1); DUMP(2); DUMP(3); DUMP(4); DUMP(5); DUMP(6); DUMP(7); DUMP(8)
	DUMP(9); DUMP(10); DUMP(11); DUMP(12); DUMP(13); DUMP(14); DUMP(15); DUMP(16)
	DUMP(17); DUMP(18); DUMP(19); DUMP(20); DUMP(21); DUMP(22); DUMP(23); DUMP(24)
	DUMP(25); DUMP(26); DUMP(27); DUMP(28); DUMP(29); DUMP(30); DUMP(31)
ua_ecall3:
	ecall

	/* 4. The faults: breakpoint, illegal, a load from an unmapped page, a store to the code. */
	.globl	ua_ebreak, ua_illegal, ua_load, ua_store, ua_ecall4
ua_ebreak:
	ebreak
ua_illegal:
	.word	0
	li	t0, UTEST_UNMAPPED
ua_load:
	ld	t1, 0(t0)
	lla	t0, ua_start
ua_store:
	sd	t1, 0(t0)
	/* 5. The kernel raises SSIP before it returns: the interrupt is taken at the next pc. */
ua_ecall4:
	ecall

	/* 5b. The timer (D-41): the kernel arms it at this call; the program fills every register and
	 * spins until the interrupt, after which the kernel resumes it past the loop to dump them. */
	.globl	ua_timer1, ua_spin, ua_after_spin, ua_timer2
ua_timer1:
	ecall
	FILL(1); FILL(2); FILL(3); FILL(4); FILL(5); FILL(6); FILL(7); FILL(8)
	FILL(9); FILL(10); FILL(11); FILL(12); FILL(13); FILL(14); FILL(15); FILL(16)
	FILL(17); FILL(18); FILL(19); FILL(20); FILL(21); FILL(22); FILL(23); FILL(24)
	FILL(25); FILL(26); FILL(27); FILL(28); FILL(29); FILL(30); FILL(31)
ua_spin:
	j	ua_spin
ua_after_spin:
	DUMP(1); DUMP(2); DUMP(3); DUMP(4); DUMP(5); DUMP(6); DUMP(7); DUMP(8)
	DUMP(9); DUMP(10); DUMP(11); DUMP(12); DUMP(13); DUMP(14); DUMP(15); DUMP(16)
	DUMP(17); DUMP(18); DUMP(19); DUMP(20); DUMP(21); DUMP(22); DUMP(23); DUMP(24)
	DUMP(25); DUMP(26); DUMP(27); DUMP(28); DUMP(29); DUMP(30); DUMP(31)
ua_timer2:
	ecall

	/* 6. FP: a pattern in every register and fcsr, then thread B runs. */
	.globl	ua_ecall5, ua_ecall6
	li	t0, 0x3ff0000000000000
	FPA(0); FPA(1); FPA(2); FPA(3); FPA(4); FPA(5); FPA(6); FPA(7)
	FPA(8); FPA(9); FPA(10); FPA(11); FPA(12); FPA(13); FPA(14); FPA(15)
	FPA(16); FPA(17); FPA(18); FPA(19); FPA(20); FPA(21); FPA(22); FPA(23)
	FPA(24); FPA(25); FPA(26); FPA(27); FPA(28); FPA(29); FPA(30); FPA(31)
	li	t0, 0x65
	fscsr	t0
ua_ecall5:
	ecall
	/* 7. Back on A: its FP state to the dump. */
	FSD(0); FSD(1); FSD(2); FSD(3); FSD(4); FSD(5); FSD(6); FSD(7)
	FSD(8); FSD(9); FSD(10); FSD(11); FSD(12); FSD(13); FSD(14); FSD(15)
	FSD(16); FSD(17); FSD(18); FSD(19); FSD(20); FSD(21); FSD(22); FSD(23)
	FSD(24); FSD(25); FSD(26); FSD(27); FSD(28); FSD(29); FSD(30); FSD(31)
	frcsr	t0
	sd	t0, 256(a0)
ua_ecall6:
	ecall

	/* 8. Vector (only where the kernel saves it): each register group a byte, then vl = 3 at e32. */
	.globl	ua_ecall7, ua_ecall8
	vsetvli	t1, zero, e8, m8, ta, ma
	li	t2, 0x11
	vmv.v.x	v0, t2
	li	t2, 0x22
	vmv.v.x	v8, t2
	li	t2, 0x33
	vmv.v.x	v16, t2
	li	t2, 0x44
	vmv.v.x	v24, t2
	li	t0, 3
	vsetvli	t1, t0, e32, m1, ta, ma
	csrwi	vxrm, 2
ua_ecall7:
	ecall
	/* 9. Back on A: its vector state to the dump. */
	csrr	t0, vl
	sd	t0, 0(a0)
	csrr	t0, vtype
	sd	t0, 8(a0)
	csrr	t0, vstart
	sd	t0, 16(a0)
	csrr	t0, vcsr
	sd	t0, 24(a0)
	csrr	t1, vlenb
	slli	t1, t1, 3
	addi	t0, a0, 64
	vs8r.v	v0, (t0)
	add	t0, t0, t1
	vs8r.v	v8, (t0)
	add	t0, t0, t1
	vs8r.v	v16, (t0)
	add	t0, t0, t1
	vs8r.v	v24, (t0)
ua_ecall8:
	ecall
	/* Never resumed. */
	j	ua_ecall8

	/* Thread B: an Initial thread reads its FP state, then dirties it with its own pattern. */
	.globl	ub_start, ub_ecall1
ub_start:
	FSD(0); FSD(1); FSD(2); FSD(3); FSD(4); FSD(5); FSD(6); FSD(7)
	FSD(8); FSD(9); FSD(10); FSD(11); FSD(12); FSD(13); FSD(14); FSD(15)
	FSD(16); FSD(17); FSD(18); FSD(19); FSD(20); FSD(21); FSD(22); FSD(23)
	FSD(24); FSD(25); FSD(26); FSD(27); FSD(28); FSD(29); FSD(30); FSD(31)
	frcsr	t0
	sd	t0, 256(a0)
	li	t0, 0x4000000000000000
	FPA(0); FPA(1); FPA(2); FPA(3); FPA(4); FPA(5); FPA(6); FPA(7)
	FPA(8); FPA(9); FPA(10); FPA(11); FPA(12); FPA(13); FPA(14); FPA(15)
	FPA(16); FPA(17); FPA(18); FPA(19); FPA(20); FPA(21); FPA(22); FPA(23)
	FPA(24); FPA(25); FPA(26); FPA(27); FPA(28); FPA(29); FPA(30); FPA(31)
ub_ecall1:
	ecall
	j	ub_ecall1

	/* Thread B again, for the vector test: an Initial thread's vector state to the dump. */
	.globl	ub_vec, ub_ecall2
ub_vec:
	csrr	t0, vl
	sd	t0, 0(a0)
	csrr	t0, vtype
	sd	t0, 8(a0)
	csrr	t0, vstart
	sd	t0, 16(a0)
	csrr	t0, vcsr
	sd	t0, 24(a0)
	csrr	t1, vlenb
	slli	t1, t1, 3
	addi	t0, a0, 64
	vs8r.v	v0, (t0)
	add	t0, t0, t1
	vs8r.v	v8, (t0)
	add	t0, t0, t1
	vs8r.v	v16, (t0)
	add	t0, t0, t1
	vs8r.v	v24, (t0)
ub_ecall2:
	ecall
	j	ub_ecall2

	/* Thread C: never touches FP or vector state. */
	.globl	uc_start
uc_start:
	ecall
	j	uc_start

	.globl	utest_end
utest_end:
