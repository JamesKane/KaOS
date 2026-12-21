/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * FP and vector save, restore and zero (LLD-01.2 §4.10). The kernel's C++ is compiled without
 * F, D or V; these routines alone turn sstatus.FS or .VS on, and turn it Off again before they
 * return (the exit sets the thread's value).
 */
#include "frame.hpp"

	.section .text.context, "ax", @progbits
	.option	arch, +d, +v

#define FSD(n) fsd f##n, (8 * n)(a0)
#define FLD(n) fld f##n, (8 * n)(a0)
#define FZERO(n) fmv.d.x f##n, zero

	/* fp_save(FpArea*) */
	.balign	4
	.globl	fp_save
fp_save:
	li	t0, SSTATUS_FS_CLEAN
	csrs	sstatus, t0			/* FS != Off: FP instructions legal */
	FSD(0); FSD(1); FSD(2); FSD(3); FSD(4); FSD(5); FSD(6); FSD(7)
	FSD(8); FSD(9); FSD(10); FSD(11); FSD(12); FSD(13); FSD(14); FSD(15)
	FSD(16); FSD(17); FSD(18); FSD(19); FSD(20); FSD(21); FSD(22); FSD(23)
	FSD(24); FSD(25); FSD(26); FSD(27); FSD(28); FSD(29); FSD(30); FSD(31)
	frcsr	t1
	sd	t1, 256(a0)
	li	t0, SSTATUS_FS_MASK
	csrc	sstatus, t0			/* FS := Off */
	ret

	/* fp_restore(const FpArea*) */
	.balign	4
	.globl	fp_restore
fp_restore:
	li	t0, SSTATUS_FS_CLEAN
	csrs	sstatus, t0
	FLD(0); FLD(1); FLD(2); FLD(3); FLD(4); FLD(5); FLD(6); FLD(7)
	FLD(8); FLD(9); FLD(10); FLD(11); FLD(12); FLD(13); FLD(14); FLD(15)
	FLD(16); FLD(17); FLD(18); FLD(19); FLD(20); FLD(21); FLD(22); FLD(23)
	FLD(24); FLD(25); FLD(26); FLD(27); FLD(28); FLD(29); FLD(30); FLD(31)
	ld	t1, 256(a0)
	fscsr	t1
	li	t0, SSTATUS_FS_MASK
	csrc	sstatus, t0
	ret

	/* fp_zero() */
	.balign	4
	.globl	fp_zero
fp_zero:
	li	t0, SSTATUS_FS_CLEAN
	csrs	sstatus, t0
	FZERO(0); FZERO(1); FZERO(2); FZERO(3); FZERO(4); FZERO(5); FZERO(6); FZERO(7)
	FZERO(8); FZERO(9); FZERO(10); FZERO(11); FZERO(12); FZERO(13); FZERO(14); FZERO(15)
	FZERO(16); FZERO(17); FZERO(18); FZERO(19); FZERO(20); FZERO(21); FZERO(22); FZERO(23)
	FZERO(24); FZERO(25); FZERO(26); FZERO(27); FZERO(28); FZERO(29); FZERO(30); FZERO(31)
	fscsr	zero
	li	t0, SSTATUS_FS_MASK
	csrc	sstatus, t0
	ret

	/*
	 * vec_save(VecCsrs*, void* regs, u64 vlenb). Whole-register stores depend on neither vl nor
	 * vtype, so saving does not disturb the state it saves.
	 */
	.balign	4
	.globl	vec_save
vec_save:
	li	t0, SSTATUS_VS_INITIAL
	csrs	sstatus, t0
	csrr	t1, vstart
	csrr	t2, vl
	csrr	t3, vtype
	csrr	t4, vcsr
	sd	t1, 0(a0)
	sd	t2, 8(a0)
	sd	t3, 16(a0)
	sd	t4, 24(a0)
	csrw	vstart, zero			/* whole-register stores honour vstart */
	slli	t5, a2, 3			/* 8 registers per group */
	vs8r.v	v0, (a1)
	add	a1, a1, t5
	vs8r.v	v8, (a1)
	add	a1, a1, t5
	vs8r.v	v16, (a1)
	add	a1, a1, t5
	vs8r.v	v24, (a1)
	csrw	vstart, t1			/* the registers keep what they held */
	li	t0, SSTATUS_VS_MASK
	csrc	sstatus, t0
	ret

	/* vec_restore(const VecCsrs*, const void* regs, u64 vlenb) */
	.balign	4
	.globl	vec_restore
vec_restore:
	li	t0, SSTATUS_VS_INITIAL
	csrs	sstatus, t0
	csrw	vstart, zero
	slli	t5, a2, 3
	vl8re8.v v0, (a1)
	add	a1, a1, t5
	vl8re8.v v8, (a1)
	add	a1, a1, t5
	vl8re8.v v16, (a1)
	add	a1, a1, t5
	vl8re8.v v24, (a1)
	ld	t2, 8(a0)			/* vl */
	ld	t3, 16(a0)			/* vtype */
#if KAOS_TRAP_FLAWS
	/* Flaw 6: vtype without the saved vl (rs1 = rd = x0 keeps the vl vec_zero left). */
	lla	t4, g_trap_flaw
	lw	t4, 0(t4)
	addi	t4, t4, -6
	bnez	t4, 1f
	vsetvl	zero, zero, t3
	j	2f
1:
#endif
	vsetvl	zero, t2, t3			/* vl := saved vl (<= VLMAX of the saved vtype, so exact); */
2:						/* a saved vtype with vill restores vill and vl = 0 */
	ld	t1, 0(a0)
	csrw	vstart, t1
	ld	t4, 24(a0)
	csrw	vcsr, t4
	li	t0, SSTATUS_VS_MASK
	csrc	sstatus, t0
	ret

	/* vec_zero() */
	.balign	4
	.globl	vec_zero
vec_zero:
	li	t0, SSTATUS_VS_INITIAL
	csrs	sstatus, t0
	vsetvli	t1, zero, e8, m8, ta, ma
	vmv.v.i	v0, 0
	vmv.v.i	v8, 0
	vmv.v.i	v16, 0
	vmv.v.i	v24, 0
	li	t1, 1
	slli	t1, t1, 63			/* vtype.vill, as at reset */
	vsetvl	zero, zero, t1			/* vl := 0, vill := 1 */
	csrw	vstart, zero
	csrw	vcsr, zero
	li	t0, SSTATUS_VS_MASK
	csrc	sstatus, t0
	ret

	/* read_vlenb(): the hart's vlenb. Only on a hart with V. */
	.balign	4
	.globl	read_vlenb
read_vlenb:
	li	t0, SSTATUS_VS_INITIAL
	csrs	sstatus, t0
	csrr	a0, vlenb
	li	t0, SSTATUS_VS_MASK
	csrc	sstatus, t0
	ret
