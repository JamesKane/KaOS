/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * Ring layout constants (LLD-02.9 §2.2; Ath-02 §2, values unchanged). A queue pair is two
 * regions split by writer: the PRODUCER region holds the header, the tail, the producer's
 * wake_at and the slots; the CONSUMER region holds the head and the consumer's wake_at. Each
 * cursor and threshold has its own 128-byte line. Plain C: user programs include it too.
 */
#ifndef KAOS_ABI_RING_H
#define KAOS_ABI_RING_H

#define KAOS_RING_LINE 128u
#define KAOS_RING_OFF_HEADER 0u
#define KAOS_RING_OFF_TAIL 128u  /* producer region */
#define KAOS_RING_OFF_PWAKE 256u /* producer region: the producer's wake_at (waits for space) */
#define KAOS_RING_OFF_HEAD 384u  /* consumer region */
#define KAOS_RING_OFF_CWAKE 512u /* consumer region: the consumer's wake_at (waits for entries) */
#define KAOS_RING_OFF_SLOTS 640u /* producer region */
#define KAOS_RING_NEVER 0xFFFFFFFFFFFFFFFFull
#define KAOS_RING_MAGIC 0x52485441ull /* "ATHR" */
#define KAOS_RING_VERSION 1ull
#define KAOS_RING_MAX_SLOT 65536u
#define KAOS_RING_MAX_SLOTS (1u << 20)

/* Header words (producer region, offset 0): w0 = magic | version << 32;
 * w1 = required features (low 32, must be 0) | slot size << 32; w2 = slot count; w3 = format. */

#endif /* KAOS_ABI_RING_H */
