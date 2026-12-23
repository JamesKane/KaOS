/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* What sample.S needs from another library. */
	.text
	.globl	outside, outside_data, outside_tls
	.type	outside, @function
outside:
	ret
	.data
	.balign	8
	.type	outside_data, @object
	.size	outside_data, 8
outside_data:
	.dword	1
	.section .tdata, "awT"
	.type	outside_tls, @object
	.size	outside_tls, 8
outside_tls:
	.dword	1
