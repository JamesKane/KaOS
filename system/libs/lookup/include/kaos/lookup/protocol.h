/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* The registrar's lookup endpoint, slot 5 (LLD-03.4 §3.1). The tag is the operation; words are in
 * the message page. */
#ifndef KAOS_LOOKUP_PROTOCOL_H
#define KAOS_LOOKUP_PROTOCOL_H

enum {
	KAOS_LOOKUP_VERSION = 1,

	KAOS_LOOKUP_PROBE = 1,
	KAOS_LOOKUP_LOOKUP =
	    3, /* 2 would be SESSION: the registrar alone starts sessions with itself */
	KAOS_LOOKUP_MESSENGER = 4,
	KAOS_LOOKUP_RT_CONTEXT = 5,
	KAOS_LOOKUP_CRASHED = 6,

	KAOS_LOOKUP_NAME_MAX = 224,
	KAOS_LOOKUP_WAIT_MAX = 60000, /* ms */
	KAOS_LOOKUP_WAITING_MAX = 16, /* of one team at a time; badges by MESSENGER too */

	/* How a service speaks. */
	KAOS_LOOKUP_KIND_WORDS = 1,
	KAOS_LOOKUP_KIND_MESSAGES = 2,

	/* Reply tags (§6). NOT_READY: from `init`, while the registrar is down. */
	KAOS_LOOKUP_DONE = 0,
	KAOS_LOOKUP_BAD_REQUEST = 1,
	KAOS_LOOKUP_NOT_ALLOWED = 2,
	KAOS_LOOKUP_NOT_FOUND = 3,
	KAOS_LOOKUP_TIMED_OUT = 4,
	KAOS_LOOKUP_LIMIT = 5,
	KAOS_LOOKUP_NO_MEMORY = 6,
	KAOS_LOOKUP_NOT_READY = 7,
};

#endif /* KAOS_LOOKUP_PROTOCOL_H */
