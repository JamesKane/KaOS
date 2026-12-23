/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* What every device protocol shares: the classes, the reply tags, and the badges on a driver's
 * endpoint (LLD-05.4 §2, §3; LLD-05.1 §3.1). The tag of a message is the operation; words are in
 * the message page. */
#ifndef KAOS_DEVICES_DEVICE_H
#define KAOS_DEVICES_DEVICE_H

enum {
	KAOS_DEVICE_VERSION = 1,

	/* The classes. A mask of classes has bit n for class n. */
	KAOS_DEVICE_BLOCK = 1,
	KAOS_DEVICE_NETWORK = 2,
	KAOS_DEVICE_SERIAL = 3,
	KAOS_DEVICE_RANDOM = 4,
	KAOS_DEVICE_INPUT = 5,
	KAOS_DEVICE_AUDIO = 6,
	KAOS_DEVICE_DISPLAY = 7,
	KAOS_DEVICE_GPIO = 8,
	KAOS_DEVICE_SENSOR = 9,
	KAOS_DEVICE_POWER = 10,
	KAOS_DEVICE_CLASSES = 11, /* one more than the last */

	/* Reply tags. 0 to 7 are those of every server (kaos/logclient/protocol.h). */
	KAOS_DEV_DONE = 0,
	KAOS_DEV_BAD_REQUEST = 1,
	KAOS_DEV_NOT_ALLOWED = 2,
	KAOS_DEV_NOT_FOUND = 3,
	KAOS_DEV_BUSY = 4,
	KAOS_DEV_NO_MEMORY = 5,
	KAOS_DEV_LIMIT = 6,
	KAOS_DEV_NOT_READY = 7,
	KAOS_DEV_EXISTS = 8,
	KAOS_DEV_UNSUPPORTED = 9,
	KAOS_DEV_WOULD_BLOCK = 10,
	KAOS_DEV_IO_ERROR = 11,
	KAOS_DEV_GONE = 12,

	/* Calls that every device answers. 16 to 31 are the class's, 32 to 47 the providers'. */
	KAOS_DEV_PROBE = 1,
	KAOS_DEV_OPEN_RINGS = 2,
	KAOS_DEV_INFO = 3,
	KAOS_DEV_READ = 4,
	KAOS_DEV_WRITE = 5,
	KAOS_DEV_CONTROL = 6,
	KAOS_DEV_BELLS = 7,
	KAOS_DEV_REGION = 8,

	/* Access, in a client's badge. */
	KAOS_ACCESS_READ = 1 << 0,
	KAOS_ACCESS_WRITE = 1 << 1,
	KAOS_ACCESS_CONTROL = 1 << 2,
	KAOS_ACCESS_ALL = 7,

	/* A badge on a driver's endpoint: bits 0-38 the serial, 39 the driver minted it, 40-47 access,
	 * 48-55 the node's index, 56-59 the kind. */
	KAOS_DEVICE_BADGE_ACCESS_SHIFT = 40,
	KAOS_DEVICE_BADGE_INDEX_SHIFT = 48,
	KAOS_DEVICE_BADGE_KIND_SHIFT = 56,
	KAOS_DEVICE_BADGE_KIND_MASK = 15,
	KAOS_DEVICE_CLIENT = 0,
	KAOS_DEVICE_MANAGER = 1,
	KAOS_DEVICE_PEER = 2,
};
#define KAOS_DEVICE_BADGE_OWN 0x0000008000000000ull
#define KAOS_DEVICE_BADGE_SERIAL 0x0000007FFFFFFFFFull

#endif /* KAOS_DEVICES_DEVICE_H */
