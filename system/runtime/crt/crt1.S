/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * A program's entry (LLD-10.5 §4.4): a0 is the startup block, a1 the support page (LLD-03.1).
 * __libroot_start_main(main, startup, support) does not return.
 */
#include "abi_note.inc"

	.text
	.globl	_start
	.type	_start, @function
_start:
	.cfi_startproc
	.cfi_undefined ra		/* the unwinder stops here */
	li	gp, 0
	li	s0, 0
	andi	sp, sp, -16
	mv	a2, a1
	mv	a1, a0
	lla	a0, main
	tail	__libroot_start_main
	.cfi_endproc
	.size	_start, . - _start
