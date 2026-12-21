/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * ABI version and ceilings (LLD-02.1 §2.1). KAOS_ABI_MINOR rises with every addition
 * (§4.10); nothing here ever changes meaning.
 */
#ifndef KAOS_ABI_VERSION_H
#define KAOS_ABI_VERSION_H

enum {
	KAOS_ABI_MAJOR = 1,
	KAOS_ABI_MINOR = 0,
	KAOS_ABI_VERSION = KAOS_ABI_MAJOR * 0x10000 + KAOS_ABI_MINOR, /* major << 16 | minor */

	KAOS_CALL_MAX = 64,
	KAOS_PAGE_SIZE = 4096,
	KAOS_IPC_MAX_WORDS = 32,
	KAOS_IPC_MAX_CAPS = 3,
	KAOS_IPC_QUEUE_MAX = 4096,
	KAOS_IPC_QUEUE_DEFAULT = 64, /* endpoint_create a0 = 0 */
	KAOS_IPC_RESERVE = 4,
	KAOS_WAITSET_MAX_EVENTS = 8,
	KAOS_ATTACH_MAX_PAGES = 512,
	KAOS_SUPPLY_MAX_PAGES = 512,
	KAOS_DEBUG_MAX_WORDS = 32,
	KAOS_DEBUG_MAX_THREADS = 32,
	KAOS_LOG_WRITE_MAX = 4096,
	KAOS_THREAD_NAME_MAX = 32,
	KAOS_MAX_CORES = 64,
	KAOS_MAX_CORE_CLASSES = 8,
};

#endif /* KAOS_ABI_VERSION_H */
