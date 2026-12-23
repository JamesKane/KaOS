/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* syslog_daemon's messages (LLD-03.7 §3.4). The tag is the operation; words are in the message
 * page. */
#ifndef KAOS_LOG_PROTOCOL_H
#define KAOS_LOG_PROTOCOL_H

enum {
	KAOS_LOG_VERSION = 1,

	KAOS_LOG_PROBE = 1,
	KAOS_LOG_SESSION = 2,
	KAOS_LOG_LOG = 3,
	KAOS_LOG_TAIL = 4,

	/* SESSION's flags. */
	KAOS_LOG_READ = 1 << 0,
	KAOS_LOG_NAMES = 1 << 1,
	KAOS_LOG_RECORD_ONLY = 1 << 3,
	KAOS_LOG_NAME_MAX = 96,

	/* LOG's word 0. */
	KAOS_LOG_FACILITY_SHIFT = 3,
	KAOS_LOG_LENGTH_SHIFT = 8,
	KAOS_LOG_MORE = 1 << 16,
	KAOS_LOG_LOST_SHIFT = 32,
	KAOS_LOG_RECORD_MAX = 240,

	/* The levels are syslog.h's: 0 emergency to 7 debug. */
	KAOS_LOG_LEVEL_ERROR = 3,

	/* Reply tags, debug_server's too (§6). */
	KAOS_REPLY_DONE = 0,
	KAOS_REPLY_BAD_REQUEST = 1,
	KAOS_REPLY_NOT_ALLOWED = 2,
	KAOS_REPLY_NOT_FOUND = 3,
	KAOS_REPLY_BUSY = 4,
	KAOS_REPLY_NO_MEMORY = 5,
	KAOS_REPLY_LIMIT = 6,
	KAOS_REPLY_NOT_READY = 7,
};

#endif /* KAOS_LOG_PROTOCOL_H */
