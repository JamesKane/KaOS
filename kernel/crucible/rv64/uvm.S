/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * The memory self-test's user programs (vm_selftest.cpp): one page, position independent, mapped at
 * UVM_CODE. Each starts with a0 the domain, a1 its own thread, a2 how many turns, a3 a Memory of
 * the kernel's making; keeps its count of errors in s11; and ends with UVM_DONE, which returns if
 * the program is to go on.
 */
#include "uvm_layout.h"

	.section .rodata.uvm, "a", @progbits
	.option	norvc
	.option	arch, +a
	.balign	4096
	.globl	uvm_image, uvm_remap, uvm_copy, uvm_toggle, uvm_exec, uvm_storm, uvm_patch, uvm_caller, uvm_end
uvm_image:

	/* a1 = a new Memory of \pages with \flags. */
	.macro	create pages, flags
	li	a0, \pages
	li	a1, \flags
	li	a2, 0
	li	a3, 0
	li	a7, 5
	ecall
	want	0
	.endm
	/* \pages of \mem from its first, at \at exactly. */
	.macro	map mem, pages, at, prot
	mv	a0, s0
	mv	a1, \mem
	li	a2, 0
	li	a3, \pages
	li	a4, \at
	li	a5, (1 << 16) | \prot
	li	a7, 6
	ecall
	want	0
	.endm
	.macro	unmap pages, at
	mv	a0, s0
	li	a1, \at
	li	a2, \pages
	li	a7, 7
	ecall
	want	0
	.endm
	.macro	protect pages, at, prot
	mv	a0, s0
	li	a1, \at
	li	a2, \pages
	li	a3, \prot
	li	a7, 8
	ecall
	want	0
	.endm
	.macro	close mem
	mv	a0, \mem
	li	a1, 0
	li	a7, 1
	ecall
	want	0
	.endm
	.macro	resize mem, pages
	li	a0, 0
	mv	a1, \mem
	li	a2, \pages
	li	a7, 34
	ecall
	want	0
	.endm
	/* a0 is \value, or it is an error. */
	.macro	want value
	addi	t6, a0, -(\value)
	snez	t6, t6
	add	s11, s11, t6
	.endm
	.macro	begin
	mv	s0, a0
	mv	s1, a1
	mv	s2, a2
	mv	s3, a3
	li	s11, 0
	.endm

	/* Two objects at one address in turn: what is read is the one that is mapped. */
uvm_remap:
	begin
	create	4, 0
	mv	s4, a1
	create	4, 0
	mv	s5, a1
	map	s4, 4, UVM_A, 3
	map	s5, 4, UVM_B, 3
	li	t0, UVM_A + 2 * 4096
	li	t1, 11
	sd	t1, 0(t0)
	li	t0, UVM_B + 2 * 4096
	li	t1, 22
	sd	t1, 0(t0)
	unmap	4, UVM_A
	unmap	4, UVM_B
	li	s6, 0
1:	map	s4, 4, UVM_A, 3
	li	t0, UVM_A + 2 * 4096
	ld	a0, 0(t0)
	want	11
	unmap	4, UVM_A
	map	s5, 4, UVM_A, 3
	li	t0, UVM_A + 2 * 4096
	ld	a0, 0(t0)
	want	22
	protect	2, UVM_A + 4096, 1
	li	t0, UVM_A + 2 * 4096
	ld	a0, 0(t0)
	want	22
	li	t0, UVM_A + 3 * 4096
	sd	s6, 0(t0)
	unmap	4, UVM_A
	addi	s6, s6, 1
	bltu	s6, s2, 1b
	close	s4
	close	s5
	li	a0, UVM_REMAP
	mv	a2, s6
	j	done

	/* thread_info to a buffer over two pages, there or not: OK or BAD_ADDRESS. */
uvm_copy:
	begin
	li	s4, 0
	li	s5, 0
1:	li	s6, 0
2:	mv	a0, s1
	li	a1, UVM_C + 3 * 4096 - 16
	li	a7, 13
	ecall
	bnez	a0, 3f
	addi	s4, s4, 1
	j	4f
3:	addi	s5, s5, 1
	want	18
4:	addi	s6, s6, 1
	bltu	s6, s2, 2b
	li	a0, UVM_COPY
	mv	a1, s11
	mv	a2, s4
	mv	a3, s5
	li	a7, UVM_DONE
	ecall
	j	1b

	/* The pages under it, until the kernel has seen enough. */
uvm_toggle:
	begin
1:	map	s3, 8, UVM_C, 3
	li	t0, UVM_C + 2 * 4096
	ld	t1, 0(t0)
	resize	s3, 0
	resize	s3, 8
	li	t0, UVM_C + 7 * 4096
	ld	a0, 0(t0)
	want	0
	unmap	8, UVM_C
	li	a0, UVM_TOGGLE
	mv	a1, s11
	li	a7, UVM_DONE
	ecall
	j	1b

	/*
	 * Code written through one mapping and run through another at the same address, new each turn;
	 * and an object that takes several steps to make.
	 */
uvm_exec:
	begin
	li	s6, 0
1:	create	1, 2
	mv	s4, a1
	map	s4, 1, UVM_D, 3
	li	t0, UVM_D
	slli	t1, s6, 20
	addi	t1, t1, 0x513	/* li a0, s6 */
	sw	t1, 0(t0)
	li	t1, 0x8067	/* ret */
	sw	t1, 4(t0)
	unmap	1, UVM_D
	map	s4, 1, UVM_D, 4
	li	t0, UVM_D
	jalr	t0
	sub	a0, a0, s6
	want	0
	unmap	1, UVM_D
	close	s4
	create	200, 1
	mv	s4, a1
	close	s4
	addi	s6, s6, 1
	bltu	s6, s2, 1b
	li	a0, UVM_EXEC
	mv	a2, s6
	j	done

	/* One more in the first word of every page, with another thread doing the same. */
uvm_storm:
	begin
	li	t0, UVM_E
	li	t1, UVM_E_PAGES
	li	t2, 1
	li	t3, 4096
1:	amoadd.d	zero, t2, (t0)
	add	t0, t0, t3
	addi	t1, t1, -1
	bnez	t1, 1b
	li	a0, UVM_STORM
	li	a2, UVM_E_PAGES

	j	done

	/*
	 * A function that two other threads call gets a new first instruction, li a0, n; once
	 * SYNC_ICACHE has returned, n is told (LLD-01.3 §8.5). No one calls it while it is stored to:
	 * QEMU drops a page's translations before the store and not after it, so a core that translates
	 * between the two runs the old code, whatever fence.i it executes.
	 */
uvm_patch:
	begin
	li	s4, UVM_F_NOW
	li	s6, 1
	li	s7, 0
1:	ld	t0, 8(s4)
	bne	t0, s7, 1b
	fence	r, rw
	li	t0, UVM_F
	slli	t1, s6, 20
	addi	t1, t1, 0x513
	sw	t1, 0(t0)
	li	a0, 6
	mv	a1, s0
	li	a2, UVM_G
	li	a3, 4
	li	a7, 34
	ecall
	want	0
	fence	rw, w
	sd	s6, 0(s4)
	addi	s7, s7, 2
	addi	s6, s6, 1
	bleu	s6, s2, 1b
	li	a0, UVM_PATCH
	mv	a2, s2
	j	done

	/* Calls it once for each n told, and says so: it returns n. */
uvm_caller:
	begin
	li	s4, UVM_F_NOW
	li	s5, UVM_G
	li	s6, 0
1:	ld	s7, 0(s4)
	beq	s7, s6, 1b
	fence	r, rw
	jalr	s5
	xor	t6, a0, s7
	snez	t6, t6
	add	s11, s11, t6
	mv	s6, s7
	addi	t0, s4, 8
	li	t1, 1
	amoadd.d.rl	zero, t1, (t0)
	bltu	s6, s2, 1b
	li	a0, UVM_CALLER
	li	a2, 1

done:
	mv	a1, s11
	mv	s7, a0
	mv	s8, a2
1:	mv	a0, s7
	mv	a1, s11
	mv	a2, s8
	li	a7, UVM_DONE
	ecall
	j	1b
uvm_end:
