/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * Rights and domain authorities (LLD-02.1 §2.5, §2.6). Bits 0-7 are common to every kind; bits
 * 8-31 are the kind's own, so one bit has a meaning per kind.
 */
#ifndef KAOS_ABI_RIGHTS_H
#define KAOS_ABI_RIGHTS_H

enum {
	/* Common. Bits 5-7 are reserved: a request naming them is INVALID. */
	KAOS_RIGHT_GRANT = 1 << 0,
	KAOS_RIGHT_DESTROY = 1 << 1,
	KAOS_RIGHT_INSPECT = 1 << 2,
	KAOS_RIGHT_DEBUG = 1 << 3,
	KAOS_RIGHT_MANAGE = 1 << 4,
	KAOS_RIGHTS_COMMON = 0x1F,
	KAOS_RIGHTS_RESERVED = 0xE0,

	/* Domain */
	KAOS_RIGHT_KILL = 1 << 8,
	/* Thread */
	KAOS_RIGHT_START = 1 << 8,
	/* Sched_Context; Supply (P2) shares BIND */
	KAOS_RIGHT_BIND = 1 << 8,
	KAOS_RIGHT_CONFIGURE = 1 << 9,
	/* Memory; Window has MAP_READ and MAP_WRITE */
	KAOS_RIGHT_MAP_READ = 1 << 8,
	KAOS_RIGHT_MAP_WRITE = 1 << 9,
	KAOS_RIGHT_MAP_EXEC = 1 << 10,
	KAOS_RIGHT_RESIZE = 1 << 11,
	/* Endpoint; Badge and Trap have CALL */
	KAOS_RIGHT_CALL = 1 << 8,
	KAOS_RIGHT_REPLY = 1 << 9,
	/* Signal: RAISE, WAIT; Wait_Set: WATCH, WAIT */
	KAOS_RIGHT_RAISE = 1 << 8,
	KAOS_RIGHT_WATCH = 1 << 8,
	KAOS_RIGHT_WAIT = 1 << 9,
	/* Doorbell: ring it */
	KAOS_RIGHT_SIGNAL = 1 << 8,
	/* Line: its WAIT is bit 8 */
	KAOS_RIGHT_LINE_WAIT = 1 << 8,
	KAOS_RIGHT_ACK = 1 << 9,
	/* Stream */
	KAOS_RIGHT_ATTACH = 1 << 8,
	/* Lease (P2) */
	KAOS_RIGHT_DMA_DIRECT = 1 << 8,
	KAOS_RIGHT_DIVIDE = 1 << 9,
	/* Supply (P2): BIND, then END */
	KAOS_RIGHT_END = 1 << 9,
	/* Part (P2) */
	KAOS_RIGHT_CLAIM = 1 << 8,

	/* Domain authorities. Bit 1 was Athanor's PAGER: retired, never reused. Bits 6-31 zero. */
	KAOS_AUTH_MINT_EXEC = 1 << 0,
	KAOS_AUTH_RESERVE = 1 << 2, /* reserved */
	KAOS_AUTH_LOG = 1 << 3,
	KAOS_AUTH_HARDWARE = 1 << 4,
	KAOS_AUTH_REALTIME = 1 << 5,
};

/* Above INT_MAX, so not an enum member (C17 enums are int). */
#define KAOS_AUTH_RESERVED 0xFFFFFFC2u /* bit 1 and bits 6-31 */

#endif /* KAOS_ABI_RIGHTS_H */
