/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * The first program's start (LLD-02.1 §4.8). init starts with pc at its ELF entry, sp at the
 * top of a 256 KiB stack, a0 = &kaos_start_info (a read-only page), a1 = the user support page,
 * and every other register zero.
 */
#ifndef KAOS_ABI_START_H
#define KAOS_ABI_START_H

#include "types.h"

enum {
	KAOS_START_MAGIC = 0x4954534B,   /* "KSTI" in memory order */
	KAOS_ENTROPY_MAGIC = 0x544E454B, /* "KENT" */
	KAOS_ENTROPY_SEED_MAX = 4032,
	KAOS_ENTROPY_ZKR = 1 << 0,       /* kaos_entropy_page.sources */
	KAOS_ENTROPY_RNG_SEED = 1 << 1,
	KAOS_ENTROPY_JITTER = 1 << 2,
	KAOS_INIT_STACK_SIZE = 256 * 1024,
	KAOS_INIT_PRIORITY = 128,
};

struct kaos_start_info {
	uint32_t magic;                /* +0   KAOS_START_MAGIC */
	uint32_t abi_version;          /* +4   KAOS_ABI_VERSION */
	kaos_handle_t domain;          /* +8   own Domain: every common right, KILL */
	kaos_handle_t thread;          /* +16  own Thread */
	kaos_handle_t sched;           /* +24  own Sched_Context */
	kaos_handle_t bootfs;          /* +32  Memory, MAP_READ, the boot image (sealed) */
	kaos_handle_t log_ring;        /* +40  Memory, MAP_READ, the system log (ring.h) */
	kaos_handle_t devicetree;      /* +48  Memory, MAP_READ, the blob (sealed) */
	kaos_handle_t platform_report; /* +56  Memory, MAP_READ (platform.h) */
	kaos_handle_t entropy;         /* +64  Memory, MAP_READ|MAP_WRITE, one page */
	uint64_t msg_page;             /* +72  the thread's message page */
	uint64_t stack_base;           /* +80  lowest stack address */
	uint64_t stack_size;           /* +88 */
	uint64_t bootfs_address;       /* +96  where the boot image is mapped read-only; 0 = not */
	kaos_handle_t pressure;        /* +104 Signal, WAIT: memory pressure (P2; 0 in P1) */
	uint64_t reserved[2];          /* +112 */
};
KAOS_ABI_SIZE(struct kaos_start_info, 128);
KAOS_ABI_OFFSET(struct kaos_start_info, magic, 0);
KAOS_ABI_OFFSET(struct kaos_start_info, abi_version, 4);
KAOS_ABI_OFFSET(struct kaos_start_info, domain, 8);
KAOS_ABI_OFFSET(struct kaos_start_info, thread, 16);
KAOS_ABI_OFFSET(struct kaos_start_info, sched, 24);
KAOS_ABI_OFFSET(struct kaos_start_info, bootfs, 32);
KAOS_ABI_OFFSET(struct kaos_start_info, log_ring, 40);
KAOS_ABI_OFFSET(struct kaos_start_info, devicetree, 48);
KAOS_ABI_OFFSET(struct kaos_start_info, platform_report, 56);
KAOS_ABI_OFFSET(struct kaos_start_info, entropy, 64);
KAOS_ABI_OFFSET(struct kaos_start_info, msg_page, 72);
KAOS_ABI_OFFSET(struct kaos_start_info, stack_base, 80);
KAOS_ABI_OFFSET(struct kaos_start_info, stack_size, 88);
KAOS_ABI_OFFSET(struct kaos_start_info, bootfs_address, 96);
KAOS_ABI_OFFSET(struct kaos_start_info, pressure, 104);
KAOS_ABI_OFFSET(struct kaos_start_info, reserved, 112);

/* init overwrites the page once it has taken the seed; the kernel keeps no copy. */
struct kaos_entropy_page {
	uint32_t magic;        /* +0  KAOS_ENTROPY_MAGIC */
	uint32_t length;       /* +4  bytes of seed, <= 4032 */
	uint32_t credited;     /* +8  1 if from a credited source */
	uint32_t sources;      /* +12 KAOS_ENTROPY_ZKR, _RNG_SEED, _JITTER */
	uint8_t reserved[48];  /* +16 */
	uint8_t seed[4032];    /* +64 */
};
KAOS_ABI_SIZE(struct kaos_entropy_page, 4096);
KAOS_ABI_OFFSET(struct kaos_entropy_page, magic, 0);
KAOS_ABI_OFFSET(struct kaos_entropy_page, length, 4);
KAOS_ABI_OFFSET(struct kaos_entropy_page, credited, 8);
KAOS_ABI_OFFSET(struct kaos_entropy_page, sources, 12);
KAOS_ABI_OFFSET(struct kaos_entropy_page, reserved, 16);
KAOS_ABI_OFFSET(struct kaos_entropy_page, seed, 64);

#endif /* KAOS_ABI_START_H */
