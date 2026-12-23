/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * A team's first instructions (LLD-10.5 §4.6): a0 is the startup block, a1 the support page, tp 0.
 * Nothing in this image may be reached through a pointer before rld_relocate_self has run.
 */
#include "../crt/abi_note.inc"

	.text
	.globl	_start
	.hidden	_start
	.type	_start, @function
_start:
	.cfi_startproc
	.cfi_undefined ra
	li	gp, 0
	li	s0, 0
	andi	sp, sp, -16
	mv	s1, a0
	mv	s2, a1
	lla	a0, __ehdr_start
	lla	a1, _DYNAMIC
	call	rld_relocate_self
	mv	a0, s1
	mv	a1, s2
	lla	a2, __ehdr_start
	call	rld_main			/* the program's entry */
	mv	t0, a0
	mv	a0, s1
	mv	a1, s2
	li	s1, 0
	li	s2, 0
	li	ra, 0
	jr	t0
	.cfi_endproc
	.size	_start, . - _start
