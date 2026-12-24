/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * Messages (LLD-02.1 §3.2-§3.5): the meta word, the message page, kernel-originated messages,
 * the RV64 fault message and its verdicts. Message words travel only through the page (D-1).
 */
#ifndef KAOS_ABI_IPC_H
#define KAOS_ABI_IPC_H

#include "types.h"

/* §3.2 the meta word. */
enum {
	KAOS_META_WORDS_MASK = 0x3F, /* bits 0-5: 0-32 words */
	KAOS_META_CAPS_SHIFT = 8,    /* bits 8-9: caps sent, the last n words */
	KAOS_META_CAPS_MASK = 0x3,
	KAOS_META_RECV_CAPS_SHIFT = 32, /* bits 32-33: caps received */
};

#define KAOS_META_KERNEL 0x8000000000000000ull /* bit 63: set only by the kernel */
/* Bit 10, on ipc_call only: the deadline also covers the wait for the answer. */
#define KAOS_META_BOUNDED 0x400ull
/* Bits that must be zero in a meta word a sender gives (bit 63 included; BOUNDED but in a call). */
#define KAOS_META_SEND_RESERVED 0xFFFFFFFFFFFFFCC0ull

static inline uint64_t kaos_meta(uint32_t words, uint32_t caps)
{
	return (uint64_t)(words & KAOS_META_WORDS_MASK) |
	       ((uint64_t)(caps & KAOS_META_CAPS_MASK) << KAOS_META_CAPS_SHIFT);
}

static inline uint32_t kaos_meta_words(uint64_t meta)
{
	return (uint32_t)(meta & KAOS_META_WORDS_MASK);
}

static inline uint32_t kaos_meta_caps(uint64_t meta)
{
	return (uint32_t)((meta >> KAOS_META_CAPS_SHIFT) & KAOS_META_CAPS_MASK);
}

static inline uint32_t kaos_meta_recv_caps(uint64_t meta)
{
	return (uint32_t)((meta >> KAOS_META_RECV_CAPS_SHIFT) & KAOS_META_CAPS_MASK);
}

static inline int kaos_meta_from_kernel(uint64_t meta)
{
	return (meta & KAOS_META_KERNEL) != 0;
}

/* §3.3 the message page: one page of a Memory named in thread_create. */
struct kaos_msg_page {
	uint64_t words[32];     /* +0   the message body, both directions */
	uint64_t reserved[480]; /* +256 the kernel never reads or writes it */
};
KAOS_ABI_SIZE(struct kaos_msg_page, 4096);
KAOS_ABI_OFFSET(struct kaos_msg_page, words, 0);
KAOS_ABI_OFFSET(struct kaos_msg_page, reserved, 256);

/* §3.4 kernel-originated message tags (meta bit 63 set). */
enum {
	KAOS_KMSG_FAULT = 0,
	KAOS_KMSG_BADGE_GONE = 1,
	KAOS_KMSG_PAGE = 2,
	KAOS_KMSG_RESIZED = 3, /* P2 */
	KAOS_KMSG_FAULT_WORDS = 8,
	KAOS_KMSG_PAGE_WORDS = 3, /* thread koid, page index, flags */
	KAOS_KMSG_PAGE_WRITE = 1 << 0,
	KAOS_KMSG_RESIZED_WORDS = 1,
	KAOS_PAGE_RESUME = 0, /* a pager's reply tag after mem SUPPLY */
};

/* §3.5 the fault message: words[0..8). */
enum {
	KAOS_FAULT_W_KOID = 0,
	KAOS_FAULT_W_KIND = 1,
	KAOS_FAULT_W_ADDRESS = 2,
	KAOS_FAULT_W_PC = 3,
	KAOS_FAULT_W_SP = 4,
	KAOS_FAULT_W_SYNDROME0 = 5, /* scause */
	KAOS_FAULT_W_SYNDROME1 = 6, /* stval of an illegal instruction, else 0 */
	KAOS_FAULT_W_FLAGS = 7,

	KAOS_FAULT_UNMAPPED = 0,
	KAOS_FAULT_PERMISSION = 1,
	KAOS_FAULT_BUS = 2,
	KAOS_FAULT_ILLEGAL = 3,
	KAOS_FAULT_BREAKPOINT = 4,
	KAOS_FAULT_MISALIGNED = 5,
	KAOS_FAULT_ISA = 6, /* P4 */

	KAOS_FAULT_F_WRITE = 1 << 0,
	KAOS_FAULT_F_FETCH = 1 << 1,
	KAOS_FAULT_F_USER_WINDOW = 1 << 2,
	KAOS_FAULT_F_OOM = 1 << 3,
	KAOS_FAULT_F_LIMIT = 1 << 4,

	/* Verdicts: the reply's tag. */
	KAOS_VERDICT_RESUME = 0,
	KAOS_VERDICT_RESUME_AT = 1,   /* words: pc, sp, a0 */
	KAOS_VERDICT_KILL_THREAD = 2, /* word: exit code */
	KAOS_VERDICT_KILL_DOMAIN = 3, /* word: exit code */
	KAOS_VERDICT_PASS = 4,        /* P2, interposer only */
};

/* The exit code of a domain killed for a fault that nothing answered. */
#define KAOS_EXIT_FAULT 0xFFFFFFFF00000001ull
/* The exit code of a domain killed for an unknown verdict. */
#define KAOS_EXIT_BAD_VERDICT 0xFFFFFFFF00000004ull

#endif /* KAOS_ABI_IPC_H */
