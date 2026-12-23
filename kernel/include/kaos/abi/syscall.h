/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * System-call wrappers for RV64 (LLD-02.1 §5.1, §5.2); empty on other targets. Libsys builds the
 * typed calls on these two; its host implementation (KD-16) replaces only this header.
 */
#ifndef KAOS_ABI_SYSCALL_H
#define KAOS_ABI_SYSCALL_H

#include "types.h"

#if defined(__riscv) && __riscv_xlen == 64

struct kaos_sysret {
	uint64_t status; /* a0: a KAOS_* status */
	uint64_t r1, r2, r3, r4;
};

/* Ordinary calls: every register but a0-a4 survives. */
static inline struct kaos_sysret kaos_syscall(uint64_t num, uint64_t a0, uint64_t a1, uint64_t a2,
                                              uint64_t a3, uint64_t a4, uint64_t a5)
{
	register uint64_t x10 __asm__("a0") = a0;
	register uint64_t x11 __asm__("a1") = a1;
	register uint64_t x12 __asm__("a2") = a2;
	register uint64_t x13 __asm__("a3") = a3;
	register uint64_t x14 __asm__("a4") = a4;
	register uint64_t x15 __asm__("a5") = a5;
	register uint64_t x17 __asm__("a7") = num;
	struct kaos_sysret r = {0, 0, 0, 0, 0};
	__asm__ volatile("ecall"
	                 : "+r"(x10), "+r"(x11), "+r"(x12), "+r"(x13), "+r"(x14)
	                 : "r"(x15), "r"(x17)
	                 : "memory");
	r.status = x10;
	r.r1 = x11;
	r.r2 = x12;
	r.r3 = x13;
	r.r4 = x14;
	return r;
}

/*
 * Calls 16, 17 and 19 only (the short frame): ra, s0-s11, t0-t6 and a5-a7 may come back as zero.
 * s0 may be the frame pointer (LLD-10.5 §2.1), which no clobber can name: it is kept on the stack.
 */
static inline struct kaos_sysret kaos_syscall_short(uint64_t num, uint64_t a0, uint64_t a1,
                                                    uint64_t a2, uint64_t a3, uint64_t a4)
{
	register uint64_t x10 __asm__("a0") = a0;
	register uint64_t x11 __asm__("a1") = a1;
	register uint64_t x12 __asm__("a2") = a2;
	register uint64_t x13 __asm__("a3") = a3;
	register uint64_t x14 __asm__("a4") = a4;
	register uint64_t x17 __asm__("a7") = num;
	struct kaos_sysret r = {0, 0, 0, 0, 0};
	__asm__ volatile("addi sp, sp, -16\n\tsd s0, 0(sp)\n\tecall\n\t"
	                 "ld s0, 0(sp)\n\taddi sp, sp, 16"
	                 : "+r"(x10), "+r"(x11), "+r"(x12), "+r"(x13), "+r"(x14), "+r"(x17)
	                 :
	                 : "ra", "s1", "s2", "s3", "s4", "s5", "s6", "s7", "s8", "s9", "s10", "s11",
	                   "t0", "t1", "t2", "t3", "t4", "t5", "t6", "a5", "a6", "memory");
	r.status = x10;
	r.r1 = x11;
	r.r2 = x12;
	r.r3 = x13;
	r.r4 = x14;
	return r;
}

/* The clock, in the support page's timebase. */
static inline uint64_t kaos_rdtime(void)
{
	uint64_t t = 0;
	__asm__ volatile("rdtime %0" : "=r"(t));
	return t;
}

static inline uint64_t kaos_thread_pointer(void)
{
	uint64_t tp = 0;
	__asm__ volatile("mv %0, tp" : "=r"(tp));
	return tp;
}

#endif /* RV64 */

#endif /* KAOS_ABI_SYSCALL_H */
