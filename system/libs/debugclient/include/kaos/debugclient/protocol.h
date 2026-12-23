/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* debug_server's messages (LLD-03.7 §3.1). The tag is the operation; words are in the message page.
 * The reply tags are KAOS_REPLY_* (kaos/logclient/protocol.h). */
#ifndef KAOS_DEBUG_PROTOCOL_H
#define KAOS_DEBUG_PROTOCOL_H

enum {
	KAOS_DEBUG_VERSION = 1,

	KAOS_DEBUG_PROBE = 1,
	KAOS_DEBUG_SESSION = 2,
	KAOS_DEBUG_TEAMS = 3,
	KAOS_DEBUG_TEAM = 4,
	KAOS_DEBUG_ATTACH = 5, /* P2.registrar */
	KAOS_DEBUG_DETACH = 6, /* P2.registrar */
	KAOS_DEBUG_END = 7,    /* P2.registrar */
	KAOS_DEBUG_ANSWER = 8, /* P2.registrar */

	/* SESSION's flags. */
	KAOS_DEBUG_SERVICE = 1 << 0,
	KAOS_DEBUG_LIST = 1 << 1,
	KAOS_DEBUG_MAY_ATTACH = 1 << 2,
	KAOS_DEBUG_RECORD_ONLY = 1 << 3,
	KAOS_DEBUG_CLIENT = 1 << 4,

	KAOS_DEBUG_NAME_MAX = 96,
	KAOS_DEBUG_PATH_MAX = 120,
	KAOS_DEBUG_NAME_WORD = 3,
	KAOS_DEBUG_PATH_WORD = 15,
	KAOS_DEBUG_SESSION_WORDS = 31, /* with the domain, the last */
	KAOS_DEBUG_TEAMS_MAX = 15,     /* in one reply */
};

/* A badge's value is the team's koid; with this bit, a session that a LOOKUP opened. */
#define KAOS_BADGE_DEBUG_CLIENT 0x4000000000000000ull

#endif /* KAOS_DEBUG_PROTOCOL_H */
