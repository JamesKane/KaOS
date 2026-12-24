/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* The class `block` (LLD-05.5 §2, §3): sessions, ranges, and what is in the two rings. */
#ifndef KAOS_DEVICES_DISK_H
#define KAOS_DEVICES_DISK_H

#include <kaos/abi/ring.h>
#include <kaos/abi/types.h>
#include <kaos/devices/device.h>

enum {
	KAOS_BLOCK_VERSION = 1,

	KAOS_BLOCK_SESSION = 2, /* calls; the others are kaos/devices/device.h's */
	KAOS_BLOCK_RANGE = 16,

	KAOS_BLOCK_REQUESTS = 0x4B425231, /* "KBR1", "KBC1": the rings' formats */
	KAOS_BLOCK_COMPLETIONS = 0x4B424331,

	KAOS_BLOCK_DEPTH_MAX = 256,
	KAOS_BLOCK_DEPTH = 64,
	KAOS_BLOCK_POOL_MIN = 64 << 10,
	KAOS_BLOCK_POOL = 1 << 20,
	KAOS_BLOCK_POOL_MAX = 8 << 20,
	KAOS_BLOCK_POOL_UNIT = 4096,
	KAOS_BLOCK_TRANSFER_MAX = 1 << 20,

	KAOS_BLOCK_OP_FLUSH = KAOS_DEVICE_BLOCK * 0x10000 + 1, /* of CONTROL */

	KAOS_BLOCK_READ = 1, /* kaos_block_request.op */
	KAOS_BLOCK_WRITE = 2,
	KAOS_BLOCK_FLUSH = 3,
	KAOS_BLOCK_DISCARD = 4,
	KAOS_BLOCK_WRITE_ZEROES = 5,

	KAOS_BLOCK_WITH_FUA = 1 << 0, /* .flags */
	KAOS_BLOCK_SYNC = 1 << 1,

	KAOS_BLOCK_MEDIUM = 32, /* kaos_block_completion.status, after the reply tags */
	KAOS_BLOCK_NO_SPACE = 33,

	KAOS_BLOCK_CACHE = 1 << 0, /* kaos_block_info.flags */
	KAOS_BLOCK_FUA = 1 << 1,
	KAOS_BLOCK_CAN_DISCARD = 1 << 2,
	KAOS_BLOCK_ZEROES = 1 << 3,
	KAOS_BLOCK_REMOVABLE = 1 << 4,
	KAOS_BLOCK_ROTATIONAL = 1 << 5,
	KAOS_BLOCK_READ_ONLY = 1 << 6,
	KAOS_BLOCK_CACHE_KEPT = 1 << 7,
};

struct kaos_block_info {
	uint64_t blocks;          /* +0  of this session's range */
	uint32_t block_size;      /* +8  all addresses count these */
	uint32_t physical_size;   /* +12 */
	uint32_t atomic_blocks;   /* +16 */
	uint32_t transfer_blocks; /* +20 */
	uint32_t flags;           /* +24 */
	uint32_t discard_blocks;  /* +28 */
	uint32_t cut_first;       /* +32 the range's first block, modulo the physical size */
	uint32_t start_number;    /* +36 of the driver */
	uint64_t reserved[4];     /* +40 */
	uint64_t device_blocks;   /* +72 */
};
KAOS_ABI_SIZE(struct kaos_block_info, 80);
KAOS_ABI_OFFSET(struct kaos_block_info, device_blocks, 72);

struct kaos_block_request {
	uint64_t tag;         /* +0  the client's; comes back */
	uint16_t op, flags;   /* +8 */
	uint32_t blocks;      /* +12 */
	uint64_t first;       /* +16 from the start of the range */
	uint64_t offset;      /* +24 in the pool */
	uint64_t reserved[2]; /* +32 */
};
KAOS_ABI_SIZE(struct kaos_block_request, 48);

struct kaos_block_completion {
	uint64_t tag;       /* +0 */
	uint32_t status;    /* +8  KAOS_DEV_*, KAOS_BLOCK_MEDIUM, KAOS_BLOCK_NO_SPACE */
	uint32_t reserved;  /* +12 */
	uint64_t block;     /* +16 the first that failed, from the start of the range */
	uint64_t reserved1; /* +24 */
};
KAOS_ABI_SIZE(struct kaos_block_completion, 32);

/* The regions: the client's has the producer part of the requests, then a page with the consumer
 * part of the completions; the driver's the two others. */
static inline uint64_t kaos_block_ring_bytes(uint64_t slot, uint64_t depth)
{
	return (KAOS_RING_OFF_SLOTS + slot * depth + 4095) & ~(uint64_t)4095;
}
static inline uint64_t kaos_block_requests_bytes(uint64_t depth)
{
	return kaos_block_ring_bytes(sizeof(struct kaos_block_request), depth);
}
static inline uint64_t kaos_block_completions_bytes(uint64_t depth)
{
	return kaos_block_ring_bytes(sizeof(struct kaos_block_completion), depth);
}

#endif /* KAOS_DEVICES_DISK_H */
