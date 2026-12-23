/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * The ABI note every executable and shared object carries once (LLD-10.5 §3.1). The driver gives
 * __kaos_isa_need from the effective -march.
 */
#include "abi_version.inc"

#ifndef KAOS_NOTE_FLAGS
#define KAOS_NOTE_FLAGS 0
#endif

	.hidden	__kaos_isa_need		/* or a library would want it from the others */
	.section .note.kaos.abi, "a", @note
	.balign	4
	.word	5			/* namesz */
	.word	32			/* descsz */
	.word	1			/* KAOS_NOTE_ABI */
	.asciz	"KaOS"
	.balign	4
	.word	1			/* note_version */
	.word	KAOS_NOTE_ABI_VERSION
	.quad	__kaos_isa_need
	.word	KAOS_NOTE_FLAGS
	.zero	12
	.section .note.GNU-stack, "", @progbits
