/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * A volume's indexes (LLD-06.5 §4.1). They are the volume's: a team needs the right to manage it
 * at the volume's root as it reaches it, else B_NOT_ALLOWED. The functions answer B_OK or the
 * error itself; `errno` is libroot's matter.
 */
#ifndef _FS_INDEX_H
#define _FS_INDEX_H

#include <OS.h>
#include <StorageDefs.h>

typedef struct B_ABI_PLAIN index_info {
	uint32 type;
	off_t size; /* the number of its entries */
	time_t modification_time;
	time_t creation_time;
	uid_t uid;
	gid_t gid;
} index_info;

/* `type`: B_INT32_TYPE, B_INT64_TYPE, B_FLOAT_TYPE, B_DOUBLE_TYPE or B_STRING_TYPE. `flags`: 0. */
B_PUBLIC status_t fs_create_index(dev_t device, const char* name, uint32 type, uint32 flags);
B_PUBLIC status_t fs_remove_index(dev_t device, const char* name);
B_PUBLIC status_t fs_stat_index(dev_t device, const char* name, index_info* info);
/*
 * The names, one after the other: `*cookie` is 0 at first; B_ENTRY_NOT_FOUND after the last.
 * `name` has B_ATTR_NAME_LENGTH + 1 bytes. (BeOS's fs_open_index_dir() with a DIR is libroot's.)
 */
B_PUBLIC status_t fs_next_index(dev_t device, uint64* cookie, char* name);

#endif /* _FS_INDEX_H */
