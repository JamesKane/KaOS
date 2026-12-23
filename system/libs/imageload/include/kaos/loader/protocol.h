/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* The loader service's messages (LLD-03.3 §3, §6). The tag is the operation; words are in the
 * message page. */
#ifndef KAOS_LOADER_PROTOCOL_H
#define KAOS_LOADER_PROTOCOL_H

enum {
	KAOS_LOADER_VERSION = 1,

	KAOS_LOADER_PROBE = 1,
	KAOS_LOADER_SESSION = 2,
	KAOS_LOADER_LOAD = 3,
	KAOS_LOADER_LOAD_BOOT = 4,
	KAOS_LOADER_RELEASE = 5,

	KAOS_LOAD_DIGEST = 1 << 0,
	KAOS_LOAD_RESOURCES = 1 << 1,
	KAOS_LOAD_NAME_MAX = 224,
	KAOS_LOAD_SESSION_BOOT = 1 << 0, /* SESSION: it may use LOAD_BOOT */

	/* A load's reply: words 0 to 7, then three for each segment, then the capabilities. */
	KAOS_LOAD_REPLY_SEGMENTS = 8,
	KAOS_LOAD_SEGMENT_WORDS = 3,
	KAOS_IMAGE_PROGRAM = 1,
	KAOS_IMAGE_LIBRARY = 2,

	/* An error reply's tag; two words of detail. */
	KAOS_LOADER_NO_VOLUME = 1,
	KAOS_LOADER_NO_FILE = 2,
	KAOS_LOADER_NO_RIGHTS = 3,
	KAOS_LOADER_NOT_AN_IMAGE = 4, /* lib/elf's error number */
	KAOS_LOADER_NEEDS_ISA = 5,
	KAOS_LOADER_NEEDS_ABI = 6,
	KAOS_LOADER_BAD_DIGEST = 7,
	KAOS_LOADER_IO = 8, /* the client's own calls that fail are this too: the kernel's status */
	KAOS_LOADER_CHANGING = 9,
	KAOS_LOADER_BUSY = 10,
	KAOS_LOADER_LIMIT = 11,
	KAOS_LOADER_NO_MEMORY = 12,
	KAOS_LOADER_BAD_REQUEST = 13,
};

#endif /* KAOS_LOADER_PROTOCOL_H */
