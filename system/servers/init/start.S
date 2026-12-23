/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* `init`'s entry (LLD-02.1 §4.8): a0 = kaos_start_info, a1 = the support page, sp = the top of the
 * stack. s0 = 0 ends the chain of frames. */
	.text
	.globl	_start
_start:
	li	s0, 0
	call	init_entry
	unimp
