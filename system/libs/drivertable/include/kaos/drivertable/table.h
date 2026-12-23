/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* The driver table of the boot image, `system/boot/drivers` (LLD-05.3 §3.2). Little-endian. The
 * header, the records, the matches, then u32 names[] and the strings. */
#ifndef KAOS_DRIVERTABLE_TABLE_H
#define KAOS_DRIVERTABLE_TABLE_H

#include <kaos/abi/types.h>

enum {
	KAOS_DRIVERS_MAGIC = 0x5652444B, /* "KDRV" in memory order */
	KAOS_DRIVERS_VERSION = 1,
	KAOS_DRIVERS_SIZE_MAX = 64 * 1024,
	KAOS_DRIVERS_MAX = 128,
	KAOS_DRIVER_MATCHES_MAX = 1024,
	KAOS_DRIVER_NAME_MAX = 31,

	KAOS_DRIVER_FAMILY = 1 << 0, /* kaos_driver_record.flags */
	KAOS_DRIVER_DMA = 1 << 1,
	KAOS_DRIVER_REALTIME = 1 << 2,
	KAOS_DRIVER_STOP_NONE = 0, /* kaos_driver_record.stop */
	KAOS_DRIVER_STOP_SELF = 1,
	KAOS_MATCH_COMPATIBLE = 1, /* kaos_driver_match.kind */
	KAOS_MATCH_VIRTIO = 2,
};

struct kaos_drivers_header {
	uint32_t magic;        /* +0 */
	uint16_t version;      /* +4 */
	uint16_t header_size;  /* +6 */
	uint32_t total;        /* +8 */
	uint16_t drivers;      /* +12 */
	uint16_t matches;      /* +14 */
	uint16_t names;        /* +16 */
	uint16_t reserved0;    /* +18 */
	uint32_t strings_at;   /* +20 */
	uint32_t strings_size; /* +24 */
	uint32_t reserved1;    /* +28 */
};
KAOS_ABI_SIZE(struct kaos_drivers_header, 32);

struct kaos_driver_record {
	uint32_t name;          /* +0  offsets in the strings */
	uint32_t image;         /* +4 */
	uint32_t flags;         /* +8 */
	uint32_t classes;       /* +12 */
	uint32_t provides;      /* +16 */
	uint8_t stop;           /* +20 */
	uint8_t attach_seconds; /* +21 */
	uint16_t reserved0;     /* +22 */
	uint32_t reserved2;     /* +24 */
	uint16_t first_syscon;  /* +28 in names[] */
	uint16_t syscons;       /* +30 */
	uint16_t first_ignore;  /* +32 */
	uint16_t ignores;       /* +34 */
	uint32_t reserved1[3];  /* +36 */
};
KAOS_ABI_SIZE(struct kaos_driver_record, 48);
KAOS_ABI_OFFSET(struct kaos_driver_record, first_syscon, 28);

struct kaos_driver_match {
	uint8_t kind;       /* +0 */
	uint8_t line;       /* +1  which of its driver's `match` lines, from 0 */
	uint16_t driver;    /* +2 */
	uint32_t value;     /* +4  a string's offset, or the virtio id */
	uint64_t reserved1; /* +8 */
};
KAOS_ABI_SIZE(struct kaos_driver_match, 16);

#endif /* KAOS_DRIVERTABLE_TABLE_H */
