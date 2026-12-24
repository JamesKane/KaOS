/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
#ifndef _FS_ATTR_H
#define _FS_ATTR_H

#include <SupportDefs.h>

typedef struct B_ABI_PLAIN attr_info {
	uint32 type;
	off_t size;
} attr_info;

#endif /* _FS_ATTR_H */
