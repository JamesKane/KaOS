/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* check-abi-layout's control: a structure one field short of its asserted size. */
#ifndef KAOS_ABI_BAD_H
#define KAOS_ABI_BAD_H

#include <stdint.h>

#ifdef __cplusplus
#define KAOS_ABI_ASSERT(cond, msg) static_assert(cond, msg)
#else
#define KAOS_ABI_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

struct kaos_bad {
	uint64_t a; /* +0 */
	uint32_t b; /* +8; the 4 bytes of c are missing */
};
KAOS_ABI_ASSERT(sizeof(struct kaos_bad) == 12, "kaos_bad is 12 bytes");

#endif
