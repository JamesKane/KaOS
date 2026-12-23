/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * How a team that crashes says why, and how its end is told (LLD-03.7 §2, §3.3; LLD-10.2 §3.1).
 */
#ifndef KAOS_CRASH_H
#define KAOS_CRASH_H

#include <kaos/abi/types.h>

/* In a7 at an `ebreak`; a0 and a1 are a text and its length, or 0. */
#define KAOS_ABORT_MAGIC 0x4B5341424F525431ull    /* "KSABORT1": abort() */
#define KAOS_DEBUGGER_MAGIC 0x4B53444247435431ull /* "KSDBGCT1": debugger() */

/* The exit code of a team that signal n ended: this + n. */
#define KAOS_EXIT_SIGNALED 0x100000000ull
enum {
	KAOS_CRASH_ILL = 4, /* POSIX's numbers */
	KAOS_CRASH_TRAP = 5,
	KAOS_CRASH_ABRT = 6,
	KAOS_CRASH_KILL = 9,
	KAOS_CRASH_BUS = 10,
	KAOS_CRASH_SEGV = 11,
};

#endif /* KAOS_CRASH_H */
