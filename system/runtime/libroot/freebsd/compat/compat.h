/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * Included before each file of FreeBSD's: what its <sys/cdefs.h> and private names stand for here.
 * With the headers beside this one it lets those files stay as they were.
 */
#ifndef KAOS_FREEBSD_COMPAT_H
#define KAOS_FREEBSD_COMPAT_H

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <wchar.h>
#include <wctype.h>

/* FreeBSD's is signed, and regexec() has values below every character. */
typedef int kaos_signed_wint;
#define wint_t kaos_signed_wint

#define __FBSDID(id)
#define __BEGIN_DECLS
#define __END_DECLS
#define __unused __attribute__((__unused__))
#define __always_inline __inline__ __attribute__((__always_inline__))
#define __dead2 __attribute__((__noreturn__))
#define __printflike(format, first) __attribute__((__format__(__printf__, format, first)))
#define __weak_reference(from, to)
#define __strong_reference(from, to)
#define __DECONST(type, value) ((type)(uintptr_t)(const void*)(value))
#define __predict_false(x) __builtin_expect((x), 0)
#define __predict_true(x) __builtin_expect((x), 1)
#define nitems(x) (sizeof((x)) / sizeof((x)[0]))

/* Versions of a function for programs of older systems: we have none. */
#define __sym_compat(name, old, version) struct kaos_unused
#define __sym_default(name, now, version) struct kaos_unused

/* The block runtime, which KaOS has not: these are null, and fts_open_b() asks before it calls. */
#define __weak_symbol __attribute__((__weak__, __visibility__("hidden")))
#define _Block_copy kaos_no_block_copy
#define _Block_release kaos_no_block_release
#define _NSConcreteGlobalBlock kaos_no_block_class
#define qsort_b kaos_no_qsort_b

/* Whiteouts are a union mount's: no volume of ours has one. */
#define DT_WHT 14
#define S_IFWHT 0160000
#define DTF_HIDEW 0
#define DTF_NODUP 0

/* The user's time zone is a link into the second; without it the time is UTC (LLD-10.1 §4.8). */
#define TZDEFAULT "/home/config/settings/timezone"
#define TZDIR "/system/data/zoneinfo"

/* tgamma() needs these; they are not libroot's to offer. */
double sinpi(double) __attribute__((__visibility__("hidden")));
double cospi(double) __attribute__((__visibility__("hidden")));

typedef float __float_t;
typedef double __double_t;
#define __CONCAT1(a, b) a##b
#define __CONCAT(a, b) __CONCAT1(a, b)

typedef unsigned int u_int;
typedef unsigned short u_short;
#define S_ISTXT S_ISVTX

#define reallocf kaos_reallocf
#define alloca __builtin_alloca
#define issetugid() 0
#define ARG_MAX (1024 * 1024)
#define CHARCLASS_NAME_MAX 14
#define _POSIX2_RE_DUP_MAX 255
#define secure_getenv getenv /* no program runs with another's rights */

/* getopt_long()'s own: setting optind to 0 is how a program starts again. */
static int optreset __unused = 1;

/* The C library's own names for its functions. */
#define _open open
#define _openat openat
#define _close close
#define _dup dup
#define _fstat fstat
#define _dirfd dirfd
#define _telldir telldir
#define __opendir2(path, flags) opendir(path)
#define __libc_sigprocmask sigprocmask
#define _fstatat fstatat
#define _pthread_mutex_lock pthread_mutex_lock
#define _pthread_mutex_unlock pthread_mutex_unlock

/* realloc() that frees what it cannot make larger. */
__unused static void* kaos_reallocf(void* at, size_t size)
{
	extern void* realloc(void*, size_t);
	extern void free(void*);
	void* now = realloc(at, size);
	if (now == NULL && size != 0) {
		free(at);
	}
	return now;
}

#endif
