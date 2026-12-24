/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * What a volume says of itself (HLD-06 §5.2). The functions answer B_OK or the error itself;
 * `errno` is libroot's matter.
 */
#ifndef _FS_INFO_H
#define _FS_INFO_H

#include <OS.h>
#include <StorageDefs.h>

/* fs_info.flags */
enum : uint32 {
	B_FS_IS_READONLY = 0x00000001,
	B_FS_IS_REMOVABLE = 0x00000002,
	B_FS_IS_PERSISTENT = 0x00000004,
	B_FS_IS_SHARED = 0x00000008,
	B_FS_HAS_MIME = 0x00010000,
	B_FS_HAS_ATTR = 0x00020000,
	B_FS_HAS_QUERY = 0x00040000,
};

typedef struct B_ABI_PLAIN fs_info {
	dev_t dev;
	ino_t root;
	uint32 flags;
	off_t block_size;
	off_t io_size;
	off_t total_blocks;
	off_t free_blocks;
	off_t total_nodes;
	off_t free_nodes;
	char device_name[128]; /* empty: a program has no name for a device that it was not given */
	char volume_name[B_FILE_NAME_LENGTH];
	char fsh_name[B_OS_NAME_LENGTH];
} fs_info;

/* The volume that the path's node is on, or an error. */
B_PUBLIC dev_t dev_for_path(const char* path);
/* The system's volumes, one after the other: `*pos` is 0 at first. B_BAD_VALUE after the last. */
B_PUBLIC dev_t next_dev(int32* pos);
/*
 * A volume that this team does not reach says its number and its name only, and
 * B_NOT_ALLOWED is not an error here: the rest is 0.
 */
B_PUBLIC status_t fs_stat_dev(dev_t dev, fs_info* info);

#endif /* _FS_INFO_H */
