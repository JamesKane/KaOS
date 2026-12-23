/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* What of the allocator is not in <stdlib.h>. */
#ifndef _MALLOC_H
#define _MALLOC_H

#include <stdlib.h>

#ifdef __cplusplus
extern "C" {
#endif

size_t malloc_usable_size(void* __block);
void* memalign(size_t __alignment, size_t __size);

#ifdef __cplusplus
}
#endif

#endif /* _MALLOC_H */
