/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * check-atomics' control for rule 3 (LLD-01.3 §4.4): an lr/sc loop in an allowed symbol (see
 * allow.txt) with a load between the lr and the sc, so the loop is not constrained.
 */
	.text
	.globl	fixture_unconstrained
fixture_unconstrained:
1:	lr.d	a3, (a0)
	ld	a4, 0(a1)
	add	a3, a3, a4
	sc.d	a5, a3, (a0)
	bnez	a5, 1b
	ret
