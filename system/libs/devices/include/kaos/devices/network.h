/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* The class `network` (LLD-05.6 §2, §3): the session, and what is in the four rings. */
#ifndef KAOS_DEVICES_NETWORK_H
#define KAOS_DEVICES_NETWORK_H

#include <kaos/abi/ring.h>
#include <kaos/abi/types.h>
#include <kaos/devices/device.h>

enum {
	KAOS_NET_VERSION = 1,

	KAOS_NET_SESSION = 2, /* calls; INFO is kaos/devices/device.h's */
	KAOS_NET_LINK = 16,
	KAOS_NET_FILTER = 17,
	KAOS_NET_ADDRESS = 18,
	KAOS_NET_COUNTERS = 19,
	KAOS_NET_MODERATE = 20,

	KAOS_NET_FRAMES = 0x4B4E4631, /* "KNF1", "KND1": the rings' formats */
	KAOS_NET_DONE = 0x4B4E4431,

	KAOS_NET_BUFFER = 2048,
	KAOS_NET_HEADROOM = 64,
	KAOS_NET_BUFFERS_MIN = 256,
	KAOS_NET_BUFFERS = 2048,
	KAOS_NET_BUFFERS_MAX = 8192,
	KAOS_NET_SLOTS_MIN = 64,
	KAOS_NET_SLOTS = 1024,
	KAOS_NET_SLOTS_MAX = 4096,
	KAOS_NET_FRAME_MIN = 14,
	KAOS_NET_MULTICAST_MAX = 128,
	KAOS_NET_FILTER_WORDS = 28, /* addresses in one call */

	KAOS_NET_CHECKSUM_OUT = 1 << 0, /* offloads */
	KAOS_NET_CHECKSUM_IN = 1 << 1,
	KAOS_NET_CAN_SEGMENT = 1 << 2,
	KAOS_NET_CAN_HASH = 1 << 3,
	KAOS_NET_CAN_TIME = 1 << 4,

	KAOS_NET_MADE_UP = 1 << 0, /* kaos_net_info.flags: the address */

	KAOS_NET_UP = 1 << 0, /* LINK's first word */
	KAOS_NET_FULL_DUPLEX = 1 << 1,
	KAOS_NET_PAUSE_SENT = 1 << 2,
	KAOS_NET_PAUSE_TAKEN = 1 << 3,

	KAOS_NET_PROMISCUOUS = 1 << 0, /* FILTER's first word */
	KAOS_NET_ALL_MULTICAST = 1 << 1,
	KAOS_NET_FILTER_MORE = 1 << 2, /* another call has the rest */

	KAOS_NET_MORE = 1 << 0, /* kaos_net_frame.flags */
	KAOS_NET_CHECKSUM = 1 << 1,
	KAOS_NET_SEGMENT = 1 << 2,
	KAOS_NET_CHECKSUM_WRONG = 1 << 3,
	KAOS_NET_VLAN = 1 << 4,
	KAOS_NET_HASH = 1 << 5,
	KAOS_NET_TIME = 1 << 6,
};

struct kaos_net_info {
	uint8_t address[6];             /* +0 */
	uint16_t mtu_max;               /* +6 */
	uint32_t offloads;              /* +8 */
	uint32_t speed_max;             /* +12 Mbit/s; 0: not known */
	uint16_t ring_sets, hash_types; /* +16 */
	uint32_t flags;                 /* +20 */
	uint32_t reserved[10];          /* +24 */
};
KAOS_ABI_SIZE(struct kaos_net_info, 64);

struct kaos_net_counters {
	uint64_t frames_in, bytes_in;       /* +0 */
	uint64_t frames_out, bytes_out;     /* +16 */
	uint64_t errors_in, errors_out;     /* +32 */
	uint64_t no_buffer, filtered;       /* +48 */
	uint64_t bad_checksums, collisions; /* +64 */
	uint64_t resets, reserved;          /* +80 */
};
KAOS_ABI_SIZE(struct kaos_net_counters, 96);

struct kaos_net_frame {
	uint32_t buffer;                          /* +0  its number in the pool */
	uint16_t offset, length;                  /* +4  in the buffer */
	uint16_t flags;                           /* +8 */
	uint16_t checksum_start, checksum_offset; /* +10 from where, and where it goes */
	uint16_t segment, header, vlan;           /* +14 */
	uint32_t hash;                            /* +20 */
	uint64_t time_ns;                         /* +24 */
};
KAOS_ABI_SIZE(struct kaos_net_frame, 32);
KAOS_ABI_OFFSET(struct kaos_net_frame, hash, 20);

struct kaos_net_done {
	uint32_t buffer; /* +0 */
	uint32_t status; /* +4 KAOS_DEV_* */
};
KAOS_ABI_SIZE(struct kaos_net_done, 8);

/* The regions. The client's: the producer parts of `send` and `free`, then a page each for the
 * consumer parts of `sent` and `received`. The driver's: the producer parts of `received` and
 * `sent`, then a page each for the consumer parts of `send` and `free`. So both have one shape. */
static inline uint64_t kaos_net_frames_bytes(uint64_t slots)
{
	return (KAOS_RING_OFF_SLOTS + sizeof(struct kaos_net_frame) * slots + 4095) & ~(uint64_t)4095;
}
static inline uint64_t kaos_net_done_bytes(uint64_t slots)
{
	return (KAOS_RING_OFF_SLOTS + sizeof(struct kaos_net_done) * slots + 4095) & ~(uint64_t)4095;
}
static inline uint64_t kaos_net_region_bytes(uint64_t slots)
{
	return kaos_net_frames_bytes(slots) + kaos_net_done_bytes(slots) + 8192;
}

#endif /* KAOS_DEVICES_NETWORK_H */
