/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* What a driver learns about its device (LLD-05.1 §3.5): one sealed Memory in the slot `device`.
 * The arrays follow the header in the order of its counts, each at 8-byte alignment. Offsets of
 * nodes are those of the devicetree's struct block; the driver has the whole tree too. */
#ifndef KAOS_DEVICES_BLOCK_H
#define KAOS_DEVICES_BLOCK_H

#include <kaos/abi/types.h>

enum {
	KAOS_DEVICE_BLOCK_MAGIC = 0x5645444B, /* "KDEV" in memory order */
	KAOS_DEVICE_BLOCK_VERSION = 1,
	KAOS_DEVICE_NO_STREAM = 0xFFFF,
	KAOS_DEVICE_LINE_EDGE = 1 << 0, /* kaos_device_line.flags */
	KAOS_DEVICE_LINE_LOW = 1 << 1,
	KAOS_DEVICE_COHERENT = 1 << 0, /* kaos_device_stream.flags */
	KAOS_PINS_WITH_FEED = 1 << 0,  /* a PINS input's second cell: FEED applies it */
};

struct kaos_device_header {
	uint32_t magic;        /* +0 */
	uint16_t version;      /* +4 */
	uint16_t header_size;  /* +6 */
	uint32_t total;        /* +8 */
	uint32_t start_number; /* +12 1 for the first start of this driver */
	uint64_t driver_flags; /* +16 the manifest's: KAOS_DRIVER_* */
	uint16_t instances;    /* +24 */
	uint16_t ranges;       /* +26 */
	uint16_t lines;        /* +28 */
	uint16_t streams;      /* +30 */
	uint16_t feeds;        /* +32 */
	uint16_t inputs;       /* +34 */
	uint8_t reserved[28];  /* +36 */
};
KAOS_ABI_SIZE(struct kaos_device_header, 64);
KAOS_ABI_OFFSET(struct kaos_device_header, instances, 24);

struct kaos_device_instance { /* one node of the part */
	uint32_t tree_offset;     /* +0 */
	uint16_t match;           /* +4  which `match` line of the manifest */
	uint16_t number;          /* +6  n of its names */
	uint16_t first_range;     /* +8 */
	uint16_t ranges;          /* +10 */
	uint16_t first_line;      /* +12 */
	uint16_t lines;           /* +14 */
	uint16_t stream;          /* +16 KAOS_DEVICE_NO_STREAM: none */
	uint16_t reserved0;       /* +18 */
	uint32_t reserved1;       /* +20 */
	uint64_t data;            /* +24 virtio: the device id */
};
KAOS_ABI_SIZE(struct kaos_device_instance, 32);

struct kaos_device_range { /* as in `reg`: bytes, CPU addresses */
	uint64_t base;         /* +0 */
	uint64_t size;         /* +8 */
};
KAOS_ABI_SIZE(struct kaos_device_range, 16);

struct kaos_device_line {
	uint32_t source; /* +0 */
	uint32_t flags;  /* +4 */
};
KAOS_ABI_SIZE(struct kaos_device_line, 8);

struct kaos_device_stream {
	uint64_t id;       /* +0 */
	uint32_t flags;    /* +8 */
	uint32_t reserved; /* +12 */
};
KAOS_ABI_SIZE(struct kaos_device_stream, 16);

struct kaos_device_feed {
	uint32_t provider;    /* +0  the first of its nodes that is named */
	uint16_t first_input; /* +4 */
	uint16_t inputs;      /* +6 */
	uint64_t reserved;    /* +8 */
};
KAOS_ABI_SIZE(struct kaos_device_feed, 16);

struct kaos_device_input { /* one specifier, and which feed has it; sorted by feed */
	uint32_t property;     /* +0  its name, in the blob's strings */
	uint16_t index;        /* +4  the how-manieth in that property */
	uint8_t feed;          /* +6 */
	uint8_t kind;          /* +7  KAOS_INPUT_* */
	uint16_t instance;     /* +8  of the provider's nodes */
	uint16_t item;         /* +10 its number in the feed */
	uint32_t cells[3];     /* +12 */
	uint32_t node;         /* +24 the node that has the property */
	uint32_t cell_count;   /* +28 */
};
KAOS_ABI_SIZE(struct kaos_device_input, 32);
KAOS_ABI_OFFSET(struct kaos_device_input, cells, 12);

#endif /* KAOS_DEVICES_BLOCK_H */
