/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * Scalar types, handle helpers and KAOS_ABI_ASSERT (LLD-02.1 §2.2, §3.1, §5.1). Every kaos/abi
 * header compiles alone as C17 and C++23 and includes nothing but <stdint.h>, <stddef.h> and
 * its siblings.
 */
#ifndef KAOS_ABI_TYPES_H
#define KAOS_ABI_TYPES_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
#define KAOS_ABI_ASSERT(cond, msg) static_assert(cond, msg)
#else
#define KAOS_ABI_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

/* A field's offset and a structure's size, the two forms every layout check takes. */
#define KAOS_ABI_OFFSET(type, field, off)                                                          \
	KAOS_ABI_ASSERT(offsetof(type, field) == (off), #type "." #field " is at " #off)
#define KAOS_ABI_SIZE(type, size)                                                                  \
	KAOS_ABI_ASSERT(sizeof(type) == (size), #type " is " #size " bytes")

typedef uint64_t kaos_handle_t;   /* slot in bits 0-23, generation in bits 24-63 (§3.1) */
typedef uint64_t kaos_koid_t;     /* never reused, never 0; grants nothing */
typedef uint32_t kaos_status_t;   /* §2.3, zero-extended in a0 */
typedef uint32_t kaos_rights_t;   /* §2.5 */
typedef uint32_t kaos_auth_t;     /* §2.6 */
typedef uint64_t kaos_time_t;     /* ns on the monotonic clock since the kernel started */
typedef uint64_t kaos_deadline_t; /* 0 never, 1 poll, else an absolute kaos_time_t */

enum {
	KAOS_HANDLE_NULL = 0,
	KAOS_HANDLE_SLOT_BITS = 24,
	KAOS_HANDLE_GEN_BITS = 40,
	KAOS_DEADLINE_NEVER = 0,
	KAOS_DEADLINE_POLL = 1,
	KAOS_PRIO_MAX = 255,
	KAOS_PRIO_REALTIME_MIN = 192, /* 192-255 need REALTIME (§2.7) */
	KAOS_PRIO_LEND_MAX = 191,     /* priority lending (P2) stops here */
};

#define KAOS_HANDLE_SLOT_MASK 0xFFFFFFull
#define KAOS_HANDLE_GEN_MAX 0xFFFFFFFFFFull /* a slot at this generation is retired */

static inline uint32_t kaos_handle_slot(kaos_handle_t h)
{
	return (uint32_t)(h & KAOS_HANDLE_SLOT_MASK);
}

static inline uint64_t kaos_handle_gen(kaos_handle_t h)
{
	return h >> KAOS_HANDLE_SLOT_BITS;
}

static inline kaos_handle_t kaos_handle_make(uint32_t slot, uint64_t gen)
{
	return (gen << KAOS_HANDLE_SLOT_BITS) | ((uint64_t)slot & KAOS_HANDLE_SLOT_MASK);
}

#endif /* KAOS_ABI_TYPES_H */
