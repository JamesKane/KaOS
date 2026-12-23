/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* The device_manager's messages (LLD-05.1 §3). The tag is the operation; words are in the message
 * page; reply tags are KAOS_DEV_*. */
#ifndef KAOS_DEVICES_MANAGER_H
#define KAOS_DEVICES_MANAGER_H

#include <kaos/abi/types.h>

enum {
	KAOS_DEVICES_VERSION = 1,

	/* From clients. */
	KAOS_DEVICES_PROBE = 1,
	KAOS_DEVICES_SESSION = 2,
	KAOS_DEVICES_LIST = 3,
	KAOS_DEVICES_OPEN = 4,
	KAOS_DEVICES_WATCH = 5,
	KAOS_DEVICES_TRUSTED = 6,
	KAOS_DEVICES_DRIVERS = 7,
	/* From drivers. */
	KAOS_DEVICES_ATTACHED = 16,
	KAOS_DEVICES_FAILED = 17,
	KAOS_DEVICES_PUBLISH = 18,
	KAOS_DEVICES_WITHDRAW = 19,
	KAOS_DEVICES_PEER = 20,

	/* A badge that the manager minted on its own endpoint: bits 56-59. */
	KAOS_DEVICES_BADGE_SESSION = 1,
	KAOS_DEVICES_BADGE_DRIVER = 2,

	KAOS_DEVICES_NODES_MAX = 256,
	KAOS_DEVICES_DRIVERS_MAX = 56, /* that run at a time */
	KAOS_DEVICES_NAME_MAX = 63,
	KAOS_DEVICES_VENDOR_MAX = 32,
	KAOS_DEVICES_MODEL_MAX = 64,
	KAOS_DEVICES_SERIAL_MAX = 64,
	KAOS_DEVICES_TEXT_MAX = 224, /* the four of them together */

	KAOS_NODE_REMOVABLE = 1 << 0, /* kaos_device_node.flags */
	KAOS_NODE_READ_ONLY = 1 << 1,
	KAOS_NODE_TRUSTED = 1 << 2,

	/* A part's states, as DRIVERS says them (§4.4). */
	KAOS_PART_WAITING = 0,
	KAOS_PART_NO_DRIVER = 1,
	KAOS_PART_DISABLED = 2,
	KAOS_PART_STUCK = 3,
	KAOS_PART_FEEDING = 4,
	KAOS_PART_STARTING = 5,
	KAOS_PART_ADOPTING = 6,
	KAOS_PART_RUNNING = 7,
	KAOS_PART_CLEANING = 8,
	KAOS_PART_STOPPING = 9,
	KAOS_PART_FAILED = 10,

	/* Why. 1 to 5 are the driver's own words, in FAILED. */
	KAOS_WHY_NO_DEVICE = 1,
	KAOS_WHY_UNSUPPORTED = 2,
	KAOS_WHY_NO_ANSWER = 3,
	KAOS_WHY_NO_MEMORY = 4,
	KAOS_WHY_BAD_TREE = 5,
	KAOS_WHY_SHARED_PAGE = 16, /* with another driver's device */
	KAOS_WHY_TOO_LARGE = 17,   /* more than a part may have */
	KAOS_WHY_NO_PROVIDER = 18, /* no driver for something it needs */
	KAOS_WHY_PROVIDER_DISABLED = 19,
	KAOS_WHY_PROVIDER_FAILED = 20,
	KAOS_WHY_PROVIDER_STUCK = 21,
	KAOS_WHY_CIRCLE = 22,
	KAOS_WHY_ENDS = 23,   /* three in 60 s */
	KAOS_WHY_KERNEL = 24, /* no part or no start: the kernel's status is the detail */
	KAOS_WHY_IMAGE = 25,  /* it does not load: the loader's error is the detail */
	KAOS_WHY_FEED = 26,   /* refused: the provider's reply tag is the detail */
};

/* A LIST record: words 2 to 31 of the reply. The texts are name, vendor, model and serial, one
 * after another, without ends. */
struct kaos_device_node {
	uint32_t id;           /* +0 */
	uint16_t device_class; /* +4 */
	uint16_t flags;        /* +6  KAOS_NODE_* */
	uint8_t length[4];     /* +8 */
	uint32_t start_number; /* +12 of its driver */
	char text[KAOS_DEVICES_TEXT_MAX];
};
KAOS_ABI_SIZE(struct kaos_device_node, 240);

#endif /* KAOS_DEVICES_MANAGER_H */
