/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * The scheduler self-test's user program (sched_selftest.cpp): one page, position independent,
 * mapped at USCHED_CODE. The call numbers are the test's own.
 */
#include "usched_layout.h"

	.section .rodata.usched, "a", @progbits
	.option	norvc
	.option	arch, +d
	.balign	4096
	.globl	usched_image, us_hop, us_spin, us_wait, us_control, usched_end
usched_image:

	/* Each call moves the thread to another core. What fs0 held must have come along. */
us_hop:
	li	s0, 0x4010000000000000
	fmv.d.x	fs0, s0
1:	li	a7, USCHED_HOP
	ecall
	fmv.x.d	t0, fs0
	bne	t0, s0, 2f
	addi	s0, s0, 1
	fmv.d.x	fs0, s0
	j	1b
2:	li	a7, USCHED_STALE
	ecall
	j	2b

us_spin:
	addi	t0, t0, 1
	j	us_spin

us_wait:
	li	a7, USCHED_WAIT
	ecall
	j	us_wait

us_control:
	li	a7, USCHED_CONTROL
	ecall
	j	us_control
usched_end:
