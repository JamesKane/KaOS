/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* Before each of FreeBSD's test files: the names of its headers that libroot's have not. */
#ifndef KAOS_SUITE_H
#define KAOS_SUITE_H
#include <stddef.h>
/* Names that several files have. */
#define SUITE_JOIN2(a, b) a##_##b
#define SUITE_JOIN(a, b) SUITE_JOIN2(a, b)
#define testcases SUITE_JOIN(testcases, SUITE_NAME)
#define alarm_set SUITE_JOIN(alarm_set, SUITE_NAME)
#ifndef __FreeBSD__
#define __FreeBSD__ 15 /* their files are NetBSD's too */
#endif
#define __RCSID(x) struct suite_unused
#define __COPYRIGHT(x) struct suite_unused
#define __FBSDID(x) struct suite_unused
#ifndef nitems
#define nitems(x) (sizeof(x) / sizeof((x)[0]))
#endif
#ifndef __arraycount
#define __arraycount(x) nitems(x)
#endif
#ifndef __unused
#define __unused __attribute__((unused))
#endif
#ifndef __used
#define __used __attribute__((used))
#endif
#ifndef __dead2
#define __dead2 __attribute__((noreturn))
#endif
#ifndef __UNCONST
#define __UNCONST(x) ((void*)(uintptr_t)(const void*)(x))
#endif
#ifndef __strong_reference
#define __strong_reference(sym, alias) extern __typeof(sym) alias __attribute__((alias(#sym)))
#endif
#define __STRING(x) #x
#define ___STRING(x) __STRING(x)
#define __XSTRING(x) __STRING(x)
#define __dead __dead2
#define __printflike(a, b) __attribute__((format(printf, a, b)))
#define __DECONST(type, x) ((type)(uintptr_t)(const void*)(x))
#define __predict_false(x) __builtin_expect(!!(x), 0)
#define __CC_SUPPORTS___INLINE 1
#define __FreeBSD_version 1500000
#include <stdint.h>
/* FreeBSD's headers bring these with others. */
#include <sched.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#define roundup2(x, y) (((x) + ((y) - 1)) & ~((y) - 1))
#define getpagesize() ((int)sysconf(_SC_PAGESIZE))
#ifndef GETENTROPY_MAX
#define GETENTROPY_MAX 256
#endif
#define OFF_MAX INT64_MAX
/* It is enough alone there; POSIX wants MAP_PRIVATE or MAP_SHARED with it. */
enum { SUITE_ANON = MAP_ANON };
#undef MAP_ANON
#define MAP_ANON (SUITE_ANON | MAP_PRIVATE)
#define random() ((long)rand())
#define st_atimespec st_atim
#define st_mtimespec st_mtim
#define st_ctimespec st_ctim
#define timespeccmp(a, b, is)                                                                      \
	((a)->tv_sec == (b)->tv_sec ? (a)->tv_nsec is(b)->tv_nsec : (a)->tv_sec is(b)->tv_sec)
#define timespecadd(a, b, r)                                                                       \
	do {                                                                                           \
		(r)->tv_sec = (a)->tv_sec + (b)->tv_sec + ((a)->tv_nsec + (b)->tv_nsec) / 1000000000L;     \
		(r)->tv_nsec = ((a)->tv_nsec + (b)->tv_nsec) % 1000000000L;                                \
	} while (0)
#define timespecsub(a, b, r)                                                                       \
	do {                                                                                           \
		(r)->tv_sec = (a)->tv_sec - (b)->tv_sec;                                                   \
		(r)->tv_nsec = (a)->tv_nsec - (b)->tv_nsec;                                                \
		if ((r)->tv_nsec < 0) {                                                                    \
			(r)->tv_sec--;                                                                         \
			(r)->tv_nsec += 1000000000L;                                                           \
		}                                                                                          \
	} while (0)
#define ALLPERMS 07777
#define EDOOFUS EINVAL
#define MACHINE_ARCH "riscv64"
#define O_DIRECT 0
#define O_SHLOCK 0
#define O_EXLOCK 0
#endif
