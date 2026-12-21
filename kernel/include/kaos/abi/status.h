/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * Statuses (LLD-02.1 §2.3). a0 carries one; on any but KAOS_OK, a1-a4 are zero. Check order:
 * call number, handles, rights and authorities, other arguments, resources.
 */
#ifndef KAOS_ABI_STATUS_H
#define KAOS_ABI_STATUS_H

enum {
	KAOS_OK = 0,
	KAOS_BAD_HANDLE = 1,
	KAOS_REVOKED = 2,
	KAOS_NO_RIGHTS = 3,
	KAOS_INVALID = 4,
	KAOS_NO_MEMORY = 5,
	KAOS_BUSY = 6,
	KAOS_WOULD_BLOCK = 7,
	KAOS_TIMED_OUT = 8,
	KAOS_CANCELED = 9,
	KAOS_DEAD = 10,
	KAOS_STALE = 11,
	KAOS_POISONED = 12,
	KAOS_LIMIT = 13,
	KAOS_OUT_OF_RANGE = 14,
	KAOS_CONFLICT = 15,
	KAOS_UNSUPPORTED = 16,
	KAOS_NOT_STOPPED = 17,
	KAOS_BAD_ADDRESS = 18,
};

#endif /* KAOS_ABI_STATUS_H */
