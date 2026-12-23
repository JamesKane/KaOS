/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* The two names of FreeBSD's C library that its files want to link with. */
#include <stdlib.h>

/* For localtime.c: whether there may be other threads, and so whether to lock. */
__attribute__((__visibility__("hidden"))) int __isthreaded = 1;

/* For fts.c, whose sort with a block is never reached: see compat.h. */
__attribute__((__noreturn__, __visibility__("hidden"))) void qsort_b(void)
{
	abort();
}
