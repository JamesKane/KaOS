/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * What a file system server says of a node and of its volume (LLD-06.2 section 3.3).
 */
#ifndef KAOS_FS_NODE_H
#define KAOS_FS_NODE_H

#include <kaos/abi/types.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#define KAOS_FS_ENUM enum : uint32_t /* flags are or-ed: unsigned */
#else
#define KAOS_FS_ENUM enum
#endif

struct kaos_node_info {
	uint64_t ino;
	uint64_t size;
	uint64_t allocated;                           /* bytes on the volume, for st_blocks */
	uint64_t data_version;                        /* section 4.7 */
	int64_t created, modified, changed, accessed; /* ns since 1970 */
	uint32_t mode;                                /* type and permission bits, as in st_mode */
	uint32_t uid, gid, links;
	uint32_t flags;   /* KAOS_NODE_* */
	uint32_t rights;  /* of the fid */
	uint32_t io_size; /* for st_blksize */
	uint32_t volume;
	uint64_t txn; /* that changed it last */
	uint64_t reserved[3];
};

struct kaos_fs_info {
	uint32_t volume, flags; /* B_FS_* */
	uint64_t root, block_size, blocks, free_blocks, nodes, free_nodes;
	uint8_t uuid[16];
	char fs_name[16];
	char volume_name[40]; /* with its NUL; a longer one is cut here */
};

/* TEND's reply (LLD-06.4 section 4.12); up to KAOS_FS_BAD_MAX kaos_fs_bad follow. */
struct kaos_fs_tend {
	uint64_t running;             /* 1: a scrub is under way */
	uint64_t last;                /* when the last whole one ended, in seconds since 1970 */
	uint64_t nodes, healed, lost; /* of this pass, or of the last: of the trees */
	uint64_t blocks, bad;         /* of files: read, and with a wrong checksum */
};
struct kaos_fs_bad {
	uint64_t ino, offset;
};

KAOS_FS_ENUM{
    KAOS_FS_BAD_MAX = 8, /* in one reply */
    KAOS_NODE_UNSTABLE = 1 << 0,
    KAOS_NODE_COVERED = 1 << 1,
    KAOS_NODE_HAS_ATTRIBUTES = 1 << 2,

    /* kaos_fs_info.flags: BeOS's B_FS_* (fs_info.h). */
    KAOS_FS_IS_READONLY = 0x00000001,
    KAOS_FS_IS_REMOVABLE = 0x00000002,
    KAOS_FS_IS_PERSISTENT = 0x00000004,
    KAOS_FS_IS_SHARED = 0x00000008,
    KAOS_FS_HAS_MIME = 0x00010000,
    KAOS_FS_HAS_ATTR = 0x00020000,
    KAOS_FS_HAS_QUERY = 0x00040000,

    /* The type in a mode, as <sys/stat.h> has it. */
    KAOS_MODE_TYPE = 0170000,
    KAOS_MODE_DIR = 0040000,
    KAOS_MODE_FILE = 0100000,
    KAOS_MODE_LINK = 0120000,
    KAOS_MODE_DEVICE = 0020000,
};

#ifdef __cplusplus
}
#endif
KAOS_ABI_ASSERT(sizeof(struct kaos_node_info) == 128, "LLD-06.2 section 3.3");
KAOS_ABI_ASSERT(sizeof(struct kaos_fs_info) == 128, "LLD-06.2 section 3.3");

#endif
