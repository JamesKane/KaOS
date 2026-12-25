/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * What a handler of a fault gets as its third argument (LLD-10.2 §3.2, LLD-01.2 §4.12). A change of
 * the registers here is a change of the thread's. There is no getcontext() and its like.
 */
#ifndef _UCONTEXT_H
#define _UCONTEXT_H

#include <signal.h>

typedef unsigned long __kaos_greg_t;

typedef struct {
	__kaos_greg_t __gregs[32]; /* [0] = pc, [n] = xn */
	union {
		struct {
			unsigned long long __f[32];
			unsigned int __fcsr;
		} __d;
		unsigned char __reserved[528];
	} __fpregs;
	unsigned int __vec_present; /* 1: a __kaos_vector follows the ucontext_t */
	unsigned int __pad;
} mcontext_t;

typedef struct __kaos_ucontext {
	unsigned long uc_flags; /* bit 0: as __vec_present */
	struct __kaos_ucontext* uc_link;
	stack_t uc_stack;
	sigset_t uc_sigmask;
	mcontext_t uc_mcontext;
	unsigned long __pad;
} ucontext_t;

/* The vector registers, if the machine has any. v0 to v31 follow, vlenb bytes each. */
struct __kaos_vector {
	unsigned long vstart, vcsr, vl, vtype, vlenb;
	unsigned long __pad;
};

#endif /* _UCONTEXT_H */
