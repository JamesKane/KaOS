/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * BeOS's basic types, and the marks of an exported class (LLD-11.1 §2.1).
 */
#ifndef _SUPPORT_DEFS_H
#define _SUPPORT_DEFS_H

#include <Errors.h>
#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif

typedef int8_t int8;
typedef uint8_t uint8;
typedef int16_t int16;
typedef uint16_t uint16;
typedef int32_t int32;
typedef uint32_t uint32;
typedef int64_t int64;
typedef uint64_t uint64;
typedef unsigned char uchar;

typedef int32 status_t;
typedef int64 bigtime_t;  /* microseconds */
typedef int64 nanotime_t; /* nanoseconds */
typedef uint32 type_code;
typedef uint32 perform_code;

#define B_PRId32 PRId32
#define B_PRIu32 PRIu32
#define B_PRIx32 PRIx32
#define B_PRId64 PRId64
#define B_PRIu64 PRIu64
#define B_PRIx64 PRIx64
#define B_PRIdBIGTIME PRId64
#define B_PRIuSIZE "zu"
#define B_PRIdSSIZE "zd"

/* An exported class, function or variable. */
#ifdef __cplusplus
#define B_PUBLIC [[gnu::visibility("default")]]
#else
#define B_PUBLIC __attribute__((visibility("default")))
#endif
/* A class whose table of virtual functions may grow at its end; one whose layout is for ever. */
#if defined(__cplusplus) && defined(__clang__)
#define B_ABI_OPEN [[clang::annotate("kaos::abi_open")]]
#define B_ABI_PLAIN [[clang::annotate("kaos::abi_plain")]]
#else
#define B_ABI_OPEN
#define B_ABI_PLAIN
#endif

#define min_c(a, b) ((a) > (b) ? (b) : (a))
#define max_c(a, b) ((a) > (b) ? (a) : (b))
#define B_COUNT_OF(a) (sizeof(a) / sizeof((a)[0]))

/* Each answers the value that was there before. */
static inline void atomic_set(int32* value, int32 to)
{
	__atomic_store_n(value, to, __ATOMIC_RELEASE);
}
static inline int32 atomic_get(const int32* value)
{
	return __atomic_load_n(value, __ATOMIC_ACQUIRE);
}
static inline int32 atomic_get_and_set(int32* value, int32 to)
{
	return __atomic_exchange_n(value, to, __ATOMIC_SEQ_CST);
}
static inline int32 atomic_test_and_set(int32* value, int32 to, int32 if_it_is)
{
	__atomic_compare_exchange_n(value, &if_it_is, to, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
	return if_it_is;
}
static inline int32 atomic_add(int32* value, int32 more)
{
	return __atomic_fetch_add(value, more, __ATOMIC_SEQ_CST);
}
static inline int32 atomic_and(int32* value, int32 with)
{
	return __atomic_fetch_and(value, with, __ATOMIC_SEQ_CST);
}
static inline int32 atomic_or(int32* value, int32 with)
{
	return __atomic_fetch_or(value, with, __ATOMIC_SEQ_CST);
}
static inline void atomic_set64(int64* value, int64 to)
{
	__atomic_store_n(value, to, __ATOMIC_RELEASE);
}
static inline int64 atomic_get64(const int64* value)
{
	return __atomic_load_n(value, __ATOMIC_ACQUIRE);
}
static inline int64 atomic_get_and_set64(int64* value, int64 to)
{
	return __atomic_exchange_n(value, to, __ATOMIC_SEQ_CST);
}
static inline int64 atomic_test_and_set64(int64* value, int64 to, int64 if_it_is)
{
	__atomic_compare_exchange_n(value, &if_it_is, to, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
	return if_it_is;
}
static inline int64 atomic_add64(int64* value, int64 more)
{
	return __atomic_fetch_add(value, more, __ATOMIC_SEQ_CST);
}
static inline int64 atomic_and64(int64* value, int64 with)
{
	return __atomic_fetch_and(value, with, __ATOMIC_SEQ_CST);
}
static inline int64 atomic_or64(int64* value, int64 with)
{
	return __atomic_fetch_or(value, with, __ATOMIC_SEQ_CST);
}

#endif /* _SUPPORT_DEFS_H */
