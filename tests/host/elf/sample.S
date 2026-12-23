/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * The image elf_test changes one field of at a time: a shared library with every table and
 * relocation LLD-10.5 §4.5 allows. Linked with sample.map, which gives `answer` two versions.
 */
	.section .note.kaos.abi, "a", @note
	.balign	4
	.word	5, 32, 1
	.asciz	"KaOS"
	.balign	4
	.word	1, 0x10000
	.word	7, 0		/* RV64GC, Zba, Zbb */
	.word	2, 0, 0, 0	/* ADDON */

	.text
	.globl	answer_old, answer_new, pick, caller
	.type	answer_old, @function
answer_old:
	li	a0, 41
	ret
	.type	answer_new, @function
answer_new:
	li	a0, 42
	ret
	.type	pick, @gnu_indirect_function
pick:
	lla	a0, answer_new
	ret
	.type	caller, @function
caller:
	addi	sp, sp, -16
	call	outside@plt
	la.tls.gd a0, counter
	la.tls.ie a0, outside_tls
	ret
	.symver	answer_old, answer@ONE
	.symver	answer_new, answer@@TWO

	.section .init_array, "aw"
	.balign	8
	.dword	answer_old
	.section .fini_array, "aw"
	.balign	8
	.dword	answer_new

	.data
	.balign	8
	.globl	table
	.type	table, @object
	.size	table, 40
table:
	.dword	outside_data, answer_new, table, pick, 0

	.section .tdata, "awT"
	.globl	counter
	.type	counter, @object
	.size	counter, 8
	.balign	64
counter:
	.dword	7
	.section .tbss, "awT", @nobits
	.zero	100
