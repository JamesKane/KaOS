/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * Rings (LLD-02.1 §5.1, HLD-02 Q23).
 *
 * Queue-pair layout constants (LLD-02.9 §2.2; Ath-02 §2, values unchanged). A queue pair is two
 * regions split by writer: the PRODUCER region holds the header, the tail, the producer's
 * wake_at and the slots; the CONSUMER region holds the head and the consumer's wake_at. Each
 * cursor and threshold has its own 128-byte line.
 *
 * The system log (LLD-02.7 §4.10; Ath-02 §10): one overwrite ring for the whole machine, a
 * header page and 512 slots of 64 bytes, handed to init read-only as kaos_start_info.log_ring.
 */
#ifndef KAOS_ABI_RING_H
#define KAOS_ABI_RING_H

#include "types.h"

enum {
	KAOS_RING_LINE = 128,
	KAOS_RING_OFF_HEADER = 0,
	KAOS_RING_OFF_TAIL = 128,  /* producer region */
	KAOS_RING_OFF_PWAKE = 256, /* producer region: the producer's wake_at (waits for space) */
	KAOS_RING_OFF_HEAD = 384,  /* consumer region */
	KAOS_RING_OFF_CWAKE = 512, /* consumer region: the consumer's wake_at (waits for entries) */
	KAOS_RING_OFF_SLOTS = 640, /* producer region */
	KAOS_RING_MAX_SLOT = 65536,
	KAOS_RING_MAX_SLOTS = 1 << 20,
};

#define KAOS_RING_NEVER 0xFFFFFFFFFFFFFFFFull
/* Parts of header word 0 (magic | version << 32): 64-bit, so macros. */
#define KAOS_RING_MAGIC 0x52485441ull /* "ATHR" */
#define KAOS_RING_VERSION 1ull

/* Header words (producer region, offset 0). */
struct kaos_ring_header {
	uint64_t magic_version; /* +0  KAOS_RING_MAGIC | KAOS_RING_VERSION << 32 */
	uint64_t features_slot; /* +8  required features (low 32, must be 0) | slot size << 32 */
	uint64_t slot_count;    /* +16 a power of two, <= KAOS_RING_MAX_SLOTS */
	uint64_t format;        /* +24 */
};
KAOS_ABI_SIZE(struct kaos_ring_header, 32);
KAOS_ABI_OFFSET(struct kaos_ring_header, magic_version, 0);
KAOS_ABI_OFFSET(struct kaos_ring_header, features_slot, 8);
KAOS_ABI_OFFSET(struct kaos_ring_header, slot_count, 16);
KAOS_ABI_OFFSET(struct kaos_ring_header, format, 24);

/* The system log. */
enum {
	KAOS_LOG_PAGES = 9, /* the header page, then the slots */
	KAOS_LOG_SLOTS = 512,
	KAOS_LOG_SLOT_SIZE = 64,
	KAOS_LOG_TEXT_MAX = 40,
	KAOS_LOG_KIND_TEXT = 0, /* others reserved for trace points */
};

#define KAOS_LOG_MAGIC 0x31474F4C534F414Bull       /* "KAOSLOG1" read as a little-endian u64 */
#define KAOS_LOG_SEQ_WRITING 0xFFFFFFFFFFFFFFFFull /* a slot being written; 0: never written */

struct kaos_log_header {
	uint64_t magic;     /* +0  KAOS_LOG_MAGIC */
	uint32_t nslots;    /* +8  512 */
	uint32_t slot_size; /* +12 64 */
	uint64_t next_seq;  /* +16 the next record's sequence (from 1); release-stored */
	uint64_t boot_ns;   /* +24 clock at the first record */
};
KAOS_ABI_SIZE(struct kaos_log_header, 32);
KAOS_ABI_OFFSET(struct kaos_log_header, magic, 0);
KAOS_ABI_OFFSET(struct kaos_log_header, nslots, 8);
KAOS_ABI_OFFSET(struct kaos_log_header, slot_size, 12);
KAOS_ABI_OFFSET(struct kaos_log_header, next_seq, 16);
KAOS_ABI_OFFSET(struct kaos_log_header, boot_ns, 24);

/* The header page's start, with what came later. */
struct kaos_log_front {
	struct kaos_log_header header; /* +0 */
	uint64_t console_seq; /* +32 the first record that the kernel did not write to its console */
};
KAOS_ABI_SIZE(struct kaos_log_front, 40);
KAOS_ABI_OFFSET(struct kaos_log_front, header, 0);
KAOS_ABI_OFFSET(struct kaos_log_front, console_seq, 32);

/*
 * Slot i holds the record with sequence s, s % 512 == i. A reader copies a slot and keeps it if
 * seq was the same, and neither 0 nor KAOS_LOG_SEQ_WRITING, before and after (acquire loads).
 */
struct kaos_log_slot {
	uint64_t seq;      /* +0 */
	uint64_t time_ns;  /* +8 */
	uint16_t core;     /* +16 */
	uint8_t len;       /* +18 bytes of text, <= 40 */
	uint8_t kind;      /* +19 KAOS_LOG_KIND_* */
	uint32_t reserved; /* +20 */
	char text[40];     /* +24 ends at a newline or when full */
};
KAOS_ABI_SIZE(struct kaos_log_slot, 64);
KAOS_ABI_OFFSET(struct kaos_log_slot, seq, 0);
KAOS_ABI_OFFSET(struct kaos_log_slot, time_ns, 8);
KAOS_ABI_OFFSET(struct kaos_log_slot, core, 16);
KAOS_ABI_OFFSET(struct kaos_log_slot, len, 18);
KAOS_ABI_OFFSET(struct kaos_log_slot, kind, 19);
KAOS_ABI_OFFSET(struct kaos_log_slot, reserved, 20);
KAOS_ABI_OFFSET(struct kaos_log_slot, text, 24);

#endif /* KAOS_ABI_RING_H */
