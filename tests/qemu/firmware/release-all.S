/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * boot-qemu-lottery's firmware (LLD-01.1 §8): M-mode code for QEMU virt that, unlike OpenSBI,
 * releases every hart into the kernel's _start at once, as firmware without HSM may. It offers the
 * legacy console and nothing else: every extension probe answers 0, every other call -2.
 *
 * QEMU enters it on every hart at 0x80000000 with a0 = hart id, a1 = the devicetree; -kernel put
 * the Image at the next 2 MiB. FW_HARTS harts gather before any is released. Hart 0 first copies
 * the devicetree with one more memory reservation, this firmware's 2 MiB, so the kernel leaves it
 * alone.
 */
#define KERNEL 0x80200000
#define UART 0x10000000
#define FIRMWARE 0x80000000
#define FIRMWARE_SIZE 0x200000
#define DTB_COPY 0x80010000
#define SAVE_SHIFT 6

	.section .text.start, "ax", @progbits
	.globl	_start
_start:
	li	t0, FW_HARTS
	bgeu	a0, t0, 9f
	lla	t0, save			/* mscratch = this hart's save area */
	slli	t1, a0, SAVE_SHIFT
	add	t0, t0, t1
	csrw	mscratch, t0
	lla	t0, trap
	csrw	mtvec, t0
	li	t0, -1				/* PMP: S-mode may use everything */
	csrw	pmpaddr0, t0
	li	t0, 0x1f
	csrw	pmpcfg0, t0
	li	t0, 0xb1ff			/* every exception but the S-mode ecall */
	csrw	medeleg, t0
	li	t0, 0x222
	csrw	mideleg, t0
	li	t0, 7				/* cycle, time, instret */
	csrw	mcounteren, t0
	li	t0, (3 << 62) | 0xf0		/* STCE, PBMTE, CBZE, CBCFE, CBIE (menvcfg) */
	csrw	0x30a, t0
	csrw	mie, zero
	csrw	satp, zero
	li	t0, 3 << 11			/* MPP = S */
	csrc	mstatus, t0
	li	t0, 1 << 11
	csrs	mstatus, t0
	li	t0, KERNEL
	csrw	mepc, t0

	bnez	a0, 3f
	li	a2, DTB_COPY
	lwu	a3, 4(a1)			/* totalsize */
	rev8	a3, a3
	srli	a3, a3, 32
	lwu	a4, 16(a1)			/* off_mem_rsvmap */
	rev8	a4, a4
	srli	a4, a4, 32
	li	t0, 0				/* the bytes before the map stay; the rest moves by 16 */
1:	add	t1, a1, t0
	lbu	t2, 0(t1)
	add	t1, a2, t0
	bltu	t0, a4, 2f
	addi	t1, t1, 16
2:	sb	t2, 0(t1)
	addi	t0, t0, 1
	bltu	t0, a3, 1b
	add	t1, a2, a4			/* the new first entry */
	li	t0, FIRMWARE
	rev8	t0, t0
	sd	t0, 0(t1)
	li	t0, FIRMWARE_SIZE
	rev8	t0, t0
	sd	t0, 8(t1)
	.irp	field, 4, 8, 12			/* totalsize, off_dt_struct, off_dt_strings */
	lwu	t0, \field(a2)
	rev8	t0, t0
	srli	t0, t0, 32
	addi	t0, t0, 16
	rev8	t0, t0
	srli	t0, t0, 32
	sw	t0, \field(a2)
	.endr
3:	li	a1, DTB_COPY

	lla	t0, gathered
	li	t1, 1
	amoadd.w.aqrl zero, t1, (t0)
	li	t2, FW_HARTS
1:	lw	t1, 0(t0)
	bne	t1, t2, 1b
	fence.i
	mret
9:	wfi
	j	9b

	.balign	4
trap:
	csrrw	sp, mscratch, sp
	sd	t0, 0(sp)
	sd	t1, 8(sp)
	csrr	t0, mcause
	li	t1, 9				/* an ecall from S-mode; anything else hangs here */
1:	bne	t0, t1, 1b
	csrr	t0, mepc
	addi	t0, t0, 4
	csrw	mepc, t0
	li	t0, 1				/* legacy console_putchar */
	beq	a7, t0, putchar
	li	t0, 0x10			/* base: version 0.2, every probe absent */
	bne	a7, t0, absent
	li	a0, 0
	li	a1, 0
	bnez	a6, done
	li	a1, 2
	j	done
absent:
	li	a0, -2
	li	a1, 0
	j	done
putchar:
	li	t0, UART
1:	lbu	t1, 5(t0)
	andi	t1, t1, 0x20
	beqz	t1, 1b
	sb	a0, 0(t0)
	li	a0, 0
done:
	ld	t0, 0(sp)
	ld	t1, 8(sp)
	csrrw	sp, mscratch, sp
	mret

	.section .data, "aw", @progbits
	.balign	64
gathered:
	.word	0
	.balign	64
save:
	.zero	FW_HARTS << SAVE_SHIFT
