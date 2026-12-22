/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * The boot hart's entry (LLD-01.1 §3.1, §4.1, §6): the Image header, the hart lottery, .bss,
 * early_map, the switch to Sv39 and the jump to the link address; and the secondary harts' (§4.7). Everything in .text.head runs
 * at the load address first, so it uses only PC-relative addresses (check-boot-relocs).
 *
 * In the upper half, stvec becomes LLD-01.2's trap_entry (trap.S), with sscratch = 0.
 */
#include "core_offsets.hpp"

#define SBI_LEGACY_PUTCHAR 1

/* putc(c): the legacy SBI console, one ecall per character; clobbers a0, a1, a7. */
.macro PUTC_IMM c
	li	a0, \c
	li	a7, SBI_LEGACY_PUTCHAR
	ecall
.endm

	.section .text.head, "ax", @progbits
	.globl	_start
	.globl	__kaos_image_header

	/* §3.1: the 64-byte Image header, read by QEMU -kernel and U-Boot booti. */
	.option push
	.option norvc
__kaos_image_header:
	j	_start				/* code0 */
	nop					/* code1 */
	.option pop
	.dword	0x200000			/* text_offset */
	.dword	__image_end - __image_start	/* image_size */
	.dword	0				/* flags: little-endian */
	.word	2				/* version 0.2 */
	.word	0				/* res1 */
	.dword	0				/* res2 */
	.dword	0x5643534952			/* magic "RISCV" (deprecated) */
	.word	0x05435352			/* magic2 "RSC\x05" */
	.word	0				/* res3: no PE header */

	/*
	 * a0 = hart id, a1 = devicetree PA, satp = 0, S-mode, interrupts off, PC = load PA.
	 */
_start:
	csrw	sie, zero
	csrw	sip, zero
	lla	t0, early_trap
	csrw	stvec, t0
	mv	s0, a0				/* s0 = boot hart id */
	mv	s1, a1				/* s1 = devicetree PA */

	lla	t0, g_hart_lottery		/* firmware without HSM may release every hart */
	li	t1, 1
	amoadd.w t1, t1, (t0)
	bnez	t1, park_forever		/* losers never return */

	lla	t0, __image_start		/* s2 = load PA */
	mv	s2, t0
#if KAOS_ENTRY_FLAW_E3
	/* boot-qemu-1's E3 control (LLD-01.1 §8): the devicetree pointer names the image, which is
	 * aligned and in RAM but holds no FDT magic. Only Image-flaw-e3 has this. */
	mv	s1, s2
#endif
	slli	t1, t0, 52			/* the low 12 bits (andi's immediate is signed) */
	bnez	t1, fail_E1			/* not 4 KiB aligned */

	lla	t0, __bss_start			/* .bss, 8 bytes at a time; both ends 4 KiB aligned */
	lla	t1, __bss_end
1:	bgeu	t0, t1, 2f
	sd	zero, 0(t0)
	addi	t0, t0, 8
	j	1b
2:
	lla	sp, g_boot_stack_top
	mv	a0, s2				/* early_map(load_pa, dtb_pa, &g_early_result) */
	mv	a1, s1
	lla	a2, g_early_result
	call	early_map
	bnez	a0, fail_code

	lla	t0, g_early_result
	ld	t1, EARLY_SATP(t0)
	sfence.vma
	csrw	satp, t1
	sfence.vma
	csrr	t2, satp			/* a hart without Sv39 ignores the write */
	beqz	t2, fail_E5

	ld	t3, EARLY_OFFSET(t0)		/* t3 = KERNEL_LINK_BASE - load_pa */
	lla	t4, 3f
	add	t4, t4, t3
	jr	t4				/* into the upper half */
3:	add	sp, sp, t3			/* the boot stack, by its VA */
	csrw	sscratch, zero			/* LLD-01.2 §4.1: 0 in S-mode */
	lla	t0, trap_entry			/* PC-relative, so now the VA */
	csrw	stvec, t0
	lla	tp, g_core0
	lla	t0, g_early_result		/* drop the identity gigapages */
	ld	t1, EARLY_IDENT0(t0)
	ld	t2, EARLY_IDENT1(t0)
	lla	t5, g_kernel_root
	slli	t1, t1, 3
	add	t1, t5, t1
	sd	zero, 0(t1)
	li	t6, EARLY_IDENT_NONE
	beq	t2, t6, 4f
	slli	t2, t2, 3
	add	t2, t5, t2
	sd	zero, 0(t2)
4:	sfence.vma
	mv	a0, s0				/* kernel_main(boot_hart, dtb_pa, load_pa) */
	mv	a1, s1
	mv	a2, s2
	call	kernel_main			/* [[noreturn]] */

	/*
	 * §4.7: a secondary, started by SBI HSM. a0 = hart id, a1 = its start block's PA, satp = 0,
	 * S-mode, interrupts off. The trampoline root maps the image at its load address and the
	 * whole upper half; the kernel root has no identity, so it is loaded from the upper half.
	 */
	.balign	4
	.globl	_secondary_start
_secondary_start:
	csrw	sie, zero
	csrw	sip, zero
	lla	t0, early_trap
	csrw	stvec, t0
	mv	s0, a0
	mv	s1, a1
	ld	t0, START_SATP_TRAMPOLINE(s1)
	ld	t1, START_KERNEL_OFFSET(s1)
	sfence.vma
	csrw	satp, t0
	sfence.vma
	add	s1, s1, t1			/* the start block, by its VA */
	lla	t2, 5f
	add	t2, t2, t1
	jr	t2				/* into the upper half */
5:	ld	t0, START_SATP_KERNEL(s1)
	csrw	satp, t0
	sfence.vma
	csrw	sscratch, zero			/* LLD-01.2 §4.1: 0 in S-mode */
	ld	sp, START_STACK_TOP(s1)
	ld	tp, START_CORE(s1)
	lla	t0, trap_entry			/* after tp and sp: it uses both */
	csrw	stvec, t0
	fence	rw, w
	li	t0, START_ARRIVED
	sd	t0, START_STATUS(s1)
	ld	t0, START_ENTRY(s1)
	mv	a0, s0				/* secondary_main(hartid, core) */
	mv	a1, tp
	jalr	t0				/* [[noreturn]] */

	.globl	park_forever
park_forever:
1:	wfi
	j	1b

	/*
	 * §6: before the console, a failure prints `\r\nKAOS E<n>\r\n` through the legacy SBI
	 * console and parks. fail_code takes the code (1-9) in a0.
	 */
fail_E1:
	li	a0, EARLY_E1_MISALIGNED
	j	fail_code
fail_E5:
	li	a0, EARLY_E5_NO_SV39
fail_code:
	mv	s3, a0
	PUTC_IMM '\r'
	PUTC_IMM '\n'
	PUTC_IMM 'K'
	PUTC_IMM 'A'
	PUTC_IMM 'O'
	PUTC_IMM 'S'
	PUTC_IMM ' '
	PUTC_IMM 'E'
	addi	a0, s3, '0'
	li	a7, SBI_LEGACY_PUTCHAR
	ecall
	PUTC_IMM '\r'
	PUTC_IMM '\n'
	j	park_forever

	/*
	 * E9: any trap before trap_entry. Prints `KAOS E9 scause=<hex> sepc=<hex>` and
	 * parks. Uses no stack: the trap may be a bad stack.
	 */
	.balign	4
	.globl	early_trap
early_trap:
	csrr	s4, scause
	csrr	s5, sepc
	PUTC_IMM '\r'
	PUTC_IMM '\n'
	PUTC_IMM 'K'
	PUTC_IMM 'A'
	PUTC_IMM 'O'
	PUTC_IMM 'S'
	PUTC_IMM ' '
	PUTC_IMM 'E'
	PUTC_IMM '9'
	PUTC_IMM ' '
	PUTC_IMM 's'
	PUTC_IMM 'c'
	PUTC_IMM 'a'
	PUTC_IMM 'u'
	PUTC_IMM 's'
	PUTC_IMM 'e'
	PUTC_IMM '='
	mv	s6, s4
	jal	s7, early_hex
	PUTC_IMM ' '
	PUTC_IMM 's'
	PUTC_IMM 'e'
	PUTC_IMM 'p'
	PUTC_IMM 'c'
	PUTC_IMM '='
	mv	s6, s5
	jal	s7, early_hex
	PUTC_IMM '\r'
	PUTC_IMM '\n'
	j	park_forever

	/* Prints s6 as 0x and 16 hex digits; returns through s7. Clobbers a0, a1, a7, s8, s9. */
early_hex:
	PUTC_IMM '0'
	PUTC_IMM 'x'
	li	s8, 60
1:	srl	a0, s6, s8
	andi	a0, a0, 15
	li	s9, 10
	blt	a0, s9, 2f
	addi	a0, a0, 'a' - '0' - 10
2:	addi	a0, a0, '0'
	li	a7, SBI_LEGACY_PUTCHAR
	ecall
	addi	s8, s8, -4
	bgez	s8, 1b
	jr	s7

	/* §4.6: switch_stack(top, fn): the boot stack is abandoned. */
	.section .text.switch_stack, "ax", @progbits
	.globl	switch_stack
switch_stack:
	mv	sp, a0
	mv	ra, zero
	jr	a1

	/* The lottery word is .data, not .bss: .bss is not clear when a second hart arrives. */
	.section .data.hart_lottery, "aw", @progbits
	.balign	4
	.globl	g_hart_lottery
g_hart_lottery:
	.word	0

	/* The boot stack (§2.3), used by core 0 until §4.6 step 9 moves it to percore(0). */
	.section .bss.boot_stack, "aw", @nobits
	.balign	16
	.globl	g_boot_stack
	.globl	g_boot_stack_top
g_boot_stack:
	.skip	16384
g_boot_stack_top:
