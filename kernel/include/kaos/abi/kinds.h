/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* Object kinds (LLD-02.1 §2.4): Athanor's numbers; KaOS adds none. */
#ifndef KAOS_ABI_KINDS_H
#define KAOS_ABI_KINDS_H

enum {
	KAOS_KIND_NONE = 0,
	KAOS_KIND_DOMAIN = 1,
	KAOS_KIND_THREAD = 2,
	KAOS_KIND_SCHED_CONTEXT = 3,
	KAOS_KIND_MEMORY = 4,
	KAOS_KIND_ENDPOINT = 5,
	KAOS_KIND_SIGNAL = 6,
	KAOS_KIND_WAIT_SET = 7,
	KAOS_KIND_DOORBELL = 8,
	KAOS_KIND_WINDOW = 9,
	KAOS_KIND_LINE = 10,
	KAOS_KIND_STREAM = 11,
	KAOS_KIND_TRAP = 12,
	KAOS_KIND_LEASE = 13,
	KAOS_KIND_SUPPLY = 14,      /* P2 */
	KAOS_KIND_SUBMIT_RING = 15, /* reserved, never minted in ABI 1 */
	KAOS_KIND_PART = 16,        /* auxiliary, P2 */
	KAOS_KIND_REPLY_TOKEN = 17, /* auxiliary */
	KAOS_KIND_BADGE = 18,       /* auxiliary */
	KAOS_KIND_STOP = 19,        /* auxiliary, P2 */
};

#endif /* KAOS_ABI_KINDS_H */
