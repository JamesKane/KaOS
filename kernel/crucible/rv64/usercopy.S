/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * User-memory copies (LLD-01.2 §4.7) and the boot probes' trap guards (LLD-01.3 §4.7, §4.8).
 *
 * Every instruction that may fault lies between a routine's ufix_start and ufix_end labels; one
 * UfixRecord in .ex_table names that range and the routine's landing. trap_kernel (trap.cpp)
 * resumes a fault there with a0 = stval and a1 = the status word. The caller validated the
 * range: no bounds are checked here. Copies return {a0, a1} = {0, 0} when done.
 *
 * A guard record (.ex_guard) is honoured for any exception, not only a page or access fault: a
 * probe expects an illegal instruction where the firmware withholds an extension.
 */
#include "frame.hpp"

#define UFIX(start, end, landing) \
	.pushsection .ex_table, "a", @progbits; \
	.balign 8; \
	.dword start, end, landing; \
	.popsection

#define GUARD(start, end, landing) \
	.pushsection .ex_guard, "a", @progbits; \
	.balign 8; \
	.dword start, end, landing; \
	.popsection

	.section .text.usercopy, "ax", @progbits
	.option	norvc

	/*
	 * The copy body shared by the four routines: a0 = destination, a1 = source, a2 = bytes.
	 * Byte steps until the user side (a3) is 8-aligned, 8-byte steps, then a byte tail.
	 */
.macro COPY_BODY user
	li	t6, SSTATUS_SUM
	csrs	sstatus, t6
1:	beqz	a2, 4f
	andi	t0, \user, 7
	beqz	t0, 2f
	lbu	t1, 0(a1)
	sb	t1, 0(a0)
	addi	a0, a0, 1
	addi	a1, a1, 1
	addi	a2, a2, -1
	j	1b
2:	li	t2, 8
3:	bltu	a2, t2, 5f
	ld	t1, 0(a1)
	sd	t1, 0(a0)
	addi	a0, a0, 8
	addi	a1, a1, 8
	addi	a2, a2, -8
	j	3b
5:	beqz	a2, 4f
	lbu	t1, 0(a1)
	sb	t1, 0(a0)
	addi	a0, a0, 1
	addi	a1, a1, 1
	addi	a2, a2, -1
	j	5b
4:	csrc	sstatus, t6
	li	a0, 0
	li	a1, 0
	ret
.endm

	/* CopyResult copy_from_user(void* dst, uptr usrc, size_t n) */
	.balign	4
	.globl	copy_from_user
copy_from_user:
copy_from_user_ufix_start:
	COPY_BODY a1
copy_from_user_ufix_end:
	UFIX(copy_from_user_ufix_start, copy_from_user_ufix_end, usercopy_landing)

	/* CopyResult copy_to_user(uptr udst, const void* src, size_t n) */
	.balign	4
	.globl	copy_to_user
copy_to_user:
copy_to_user_ufix_start:
	COPY_BODY a0
copy_to_user_ufix_end:
	UFIX(copy_to_user_ufix_start, copy_to_user_ufix_end, usercopy_landing)

	/* CopyResult user_load_u32(uptr uaddr, u32* out): uaddr 4-aligned (addr_wait's word) */
	.balign	4
	.globl	user_load_u32
user_load_u32:
	li	t6, SSTATUS_SUM
	csrs	sstatus, t6
user_load_u32_ufix_start:
	lw	t1, 0(a0)
user_load_u32_ufix_end:
	csrc	sstatus, t6
	sw	t1, 0(a1)
	li	a0, 0
	li	a1, 0
	ret
	UFIX(user_load_u32_ufix_start, user_load_u32_ufix_end, usercopy_landing)

	/* CopyResult user_zero(uptr udst, size_t n) */
	.balign	4
	.globl	user_zero
user_zero:
	li	t6, SSTATUS_SUM
	csrs	sstatus, t6
user_zero_ufix_start:
1:	beqz	a1, 4f
	andi	t0, a0, 7
	beqz	t0, 2f
	sb	zero, 0(a0)
	addi	a0, a0, 1
	addi	a1, a1, -1
	j	1b
2:	li	t2, 8
3:	bltu	a1, t2, 5f
	sd	zero, 0(a0)
	addi	a0, a0, 8
	addi	a1, a1, -8
	j	3b
5:	beqz	a1, 4f
	sb	zero, 0(a0)
	addi	a0, a0, 1
	addi	a1, a1, -1
	j	5b
4:
user_zero_ufix_end:
	csrc	sstatus, t6
	li	a0, 0
	li	a1, 0
	ret
	UFIX(user_zero_ufix_start, user_zero_ufix_end, usercopy_landing)

	/* a0, a1 written into the frame by trap_kernel. */
usercopy_landing:
	li	t6, SSTATUS_SUM
	csrc	sstatus, t6
	ret					/* a0 = stval, a1 = 1 | (write << 1) */

	/*
	 * The probes' guards. Each returns 0 if the instruction completed, else the guard status
	 * (1 | scause << 8). a0 = a kernel address.
	 */
	.section .text.probe, "ax", @progbits
	.option	arch, +zicbom, +zicboz

	.balign	4
	.globl	guarded_cbo_clean
guarded_cbo_clean:
guarded_cbo_clean_start:
	cbo.clean (a0)
guarded_cbo_clean_end:
	li	a0, 0
	ret
	GUARD(guarded_cbo_clean_start, guarded_cbo_clean_end, guard_landing)

	.balign	4
	.globl	guarded_cbo_zero
guarded_cbo_zero:
guarded_cbo_zero_start:
	cbo.zero (a0)
guarded_cbo_zero_end:
	li	a0, 0
	ret
	GUARD(guarded_cbo_zero_start, guarded_cbo_zero_end, guard_landing)

	.balign	4
	.globl	guarded_load
guarded_load:
guarded_load_start:
	ld	a0, 0(a0)
guarded_load_end:
	li	a0, 0
	ret
	GUARD(guarded_load_start, guarded_load_end, guard_landing)

	/* Sstc: stimecmp (0x14d) readable from S-mode (LLD-01.6 §4.9). */
	.balign	4
	.globl	guarded_stimecmp
guarded_stimecmp:
guarded_stimecmp_start:
	csrr	a0, 0x14d
guarded_stimecmp_end:
	li	a0, 0
	ret
	GUARD(guarded_stimecmp_start, guarded_stimecmp_end, guard_landing)

	/*
	 * Zkr: the seed CSR (0x015), read with a write as it must be. a0 = where the word goes;
	 * illegal without Zkr or without M-mode's leave (LLD-01.6 §4.9).
	 */
	.balign	4
	.globl	guarded_seed
guarded_seed:
guarded_seed_start:
	csrrw	a1, 0x015, zero
guarded_seed_end:
	sw	a1, 0(a0)
	li	a0, 0
	ret
	GUARD(guarded_seed_start, guarded_seed_end, guard_landing)

	/* Faults inside the kernel's own test of the guard path (trap_selftest.cpp). */
	.balign	4
	.globl	guarded_ebreak
guarded_ebreak:
guarded_ebreak_start:
	ebreak
guarded_ebreak_end:
	li	a0, 0
	ret
	GUARD(guarded_ebreak_start, guarded_ebreak_end, guard_landing)

guard_landing:
	mv	a0, a1
	ret
