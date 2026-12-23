/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* A block's layout, as FreeBSD's files take one from a program built with -fblocks. */
#ifndef KAOS_FREEBSD_BLOCK_ABI_H
#define KAOS_FREEBSD_BLOCK_ABI_H

#define DECLARE_BLOCK(result, name, ...)                                                           \
	struct {                                                                                       \
		void* isa;                                                                                 \
		int flags;                                                                                 \
		int reserved;                                                                              \
		result (*invoke)(void*, __VA_ARGS__);                                                      \
	}* name
#define GET_BLOCK_FUNCTION(name) ((name)->invoke)
#define CALL_BLOCK(name, ...) ((name)->invoke((name), __VA_ARGS__))

#endif
