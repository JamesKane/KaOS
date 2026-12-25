/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * The file protocol (LLD-06.2 section 3): the calls on a session with a file system server, the
 * ring's requests, and the calls to the vfs.
 */
#ifndef KAOS_FS_PROTOCOL_H
#define KAOS_FS_PROTOCOL_H

#include <kaos/abi/ring.h>
#include <kaos/abi/types.h>
#include <kaos/fs/node.h>

#ifdef __cplusplus
extern "C" {
#endif

KAOS_FS_ENUM{
    KAOS_FS_VERSION = 1,
    KAOS_FS_FIDS_PER_SESSION = 4096,
    KAOS_FS_FIDS_RUNTIME_LOADER = 64, /* the last ones of a team's session are runtime_loader's */
    KAOS_FS_FIDS = 65536,
    KAOS_FS_SESSIONS = 4096,
    KAOS_FS_EXPORTS = 32768,
    KAOS_FS_EXPORTS_PER_SESSION = 4096,
    KAOS_FS_PAIRS = 4,
    KAOS_FS_RING_DEPTH = 64,
    KAOS_FS_AREA = 64 * 1024,
    KAOS_FS_AREA_MAX = 4 * 1024 * 1024,
    KAOS_FS_OPEN_CALLS = 256,
    KAOS_FS_NAME_MAX = 255,
    KAOS_FS_PATH_MAX = 4095,
    KAOS_FS_LINKS_MAX = 32,
    KAOS_FS_INLINE = 216,
    KAOS_FS_DEVICES_PER_SESSION = 64,
    KAOS_FS_CLOSE_MAX = 62,

    /* Reply tags: 0 to 12 are those of every device (kaos/devices/device.h). */
    KAOS_FS_DONE = 0,
    KAOS_FS_BAD_REQUEST = 1,
    KAOS_FS_NOT_ALLOWED = 2,
    KAOS_FS_NOT_FOUND = 3,
    KAOS_FS_BUSY = 4,
    KAOS_FS_NO_MEMORY = 5,
    KAOS_FS_LIMIT = 6,
    KAOS_FS_NOT_READY = 7,
    KAOS_FS_EXISTS = 8,
    KAOS_FS_UNSUPPORTED = 9,
    KAOS_FS_WOULD_BLOCK = 10,
    KAOS_FS_IO_ERROR = 11,
    KAOS_FS_GONE = 12,
    KAOS_FS_ERROR = 13, /* of the file: word 0 is a status_t */

	/* Rights on a fid. */
    KAOS_FS_READ = 1 << 0,
    KAOS_FS_WRITE = 1 << 1,
    KAOS_FS_APPEND_ONLY = 1 << 2, /* takes away: with it WRITE can only append */
    KAOS_FS_CREATE = 1 << 3,
    KAOS_FS_DELETE = 1 << 4,
    KAOS_FS_RENAME = 1 << 5,
    KAOS_FS_READ_ATTR = 1 << 6,
    KAOS_FS_WRITE_ATTR = 1 << 7,
    KAOS_FS_QUERY = 1 << 8,
    KAOS_FS_WATCH = 1 << 9,
    KAOS_FS_EXPORT = 1 << 10,
    KAOS_FS_EXECUTE = 1 << 11,
    KAOS_FS_MANAGE = 1 << 12,
    KAOS_FS_RIGHTS = (1 << 13) - 1,

    /* Calls on a session. */
    KAOS_FS_PROBE = 1,
    KAOS_FS_SESSION = 2, /* the vfs's, on the master badge */
    KAOS_FS_RINGS = 3,
    KAOS_FS_WALK = 16,
    KAOS_FS_DUP = 17,
    KAOS_FS_CLOSE = 18,
    KAOS_FS_STAT = 19,
    KAOS_FS_SET_STAT = 20,
    KAOS_FS_SYMLINK = 21,
    KAOS_FS_LINK = 22,
    KAOS_FS_RENAME_CALL = 23,
    KAOS_FS_REMOVE = 24,
    KAOS_FS_READ_LINK = 25,
    KAOS_FS_MAP = 26,
    KAOS_FS_EXPORT_CALL = 27,
    KAOS_FS_REDEEM = 28,
    KAOS_FS_DESCRIBE = 29,
    KAOS_FS_PATH = 30,
    KAOS_FS_LOCK = 31,
    KAOS_FS_ATTR_INFO = 32,
    KAOS_FS_ATTR_READ = 33,
    KAOS_FS_ATTR_WRITE = 34,
    KAOS_FS_ATTR_REMOVE = 35,
    KAOS_FS_ATTR_RENAME = 36,
    KAOS_FS_ATTR_LIST = 37,
    KAOS_FS_PREALLOCATE = 38,
    KAOS_FS_INFO = 39,
    KAOS_FS_BY_ID = 40,
    KAOS_FS_INDEX_CREATE = 41,
    KAOS_FS_INDEX_REMOVE = 42,
    KAOS_FS_INDEX_LIST = 43,
    KAOS_FS_QUERY_CALL = 44,
    KAOS_FS_QUERY_NEXT = 45,
    /* QUERY's flags (LLD-06.5 section 3.2). */
    KAOS_FS_QUERY_SCAN = 1 << 0,
    KAOS_FS_QUERY_LIVE = 1 << 1,
    KAOS_FS_QUERY_PARSE_ONLY = 1 << 2,
    KAOS_FS_NOTICES = 46,
    KAOS_FS_WATCH_CALL = 47,
    KAOS_FS_UNWATCH = 48,
    KAOS_FS_TEND = 49,
    /* TEND's op (LLD-06.4 section 4.12). */
    KAOS_FS_TEND_STATE = 1,
    KAOS_FS_TEND_SCRUB = 2,
    KAOS_FS_TEND_SCRUB_STOP = 3,
    KAOS_FS_TEND_AUTO_ON = 7, /* what nobody asked for goes on, and stops: on battery */
    KAOS_FS_TEND_AUTO_OFF = 8,
    /* From the vfs only, on the master badge. */
    KAOS_FS_ROOT = 64,
    KAOS_FS_COVER = 65,
    KAOS_FS_IDENTIFY = 66,
    KAOS_FS_STOP = 67,
    KAOS_FS_RESIZED = 68,

    /* Badges on a server's endpoint. */
    KAOS_FS_BADGE_MASTER = 1,

    /* WALK's flags and results. */
    KAOS_FS_WALK_NO_FOLLOW = 1 << 0,
    KAOS_FS_WALK_DIRECTORY = 1 << 1,
    KAOS_FS_WALK_CREATE = 1 << 2,
    KAOS_FS_WALK_EXCL = 1 << 3,
    KAOS_FS_WALK_TRUNCATE = 1 << 4,
    KAOS_FS_WALK_MAKE_DIR = 1 << 5,
    KAOS_FS_WALK_PARENT = 1 << 6,
    KAOS_FS_WALKED_DONE = 0,
    KAOS_FS_WALKED_LINK = 1,
    KAOS_FS_WALKED_MOUNT = 2,
    KAOS_FS_WALKED_UP = 3,
    KAOS_FS_WALKED_NO_ENTRY = 4,

    /* SET_STAT's mask. */
    KAOS_FS_SET_MODE = 1 << 0,
    KAOS_FS_SET_UID = 1 << 1,
    KAOS_FS_SET_GID = 1 << 2,
    KAOS_FS_SET_SIZE = 1 << 3,
    KAOS_FS_SET_CREATED = 1 << 4,
    KAOS_FS_SET_MODIFIED = 1 << 5,
    KAOS_FS_SET_ACCESSED = 1 << 6,

    KAOS_FS_RENAME_NO_REPLACE = 1 << 0,
    KAOS_FS_REMOVE_ONLY_DIR = 1 << 0,
    KAOS_FS_REMOVE_NO_DIR = 1 << 1,
    KAOS_FS_EXPORT_ENTRY = 1 << 0,
    KAOS_FS_LOCK_UNLOCK = 0,
    KAOS_FS_LOCK_SHARED = 1,
    KAOS_FS_LOCK_EXCLUSIVE = 2,
    KAOS_FS_LOCK_NODE = 3,
    KAOS_FS_LOCK_NO_WAIT = 1 << 0,
    KAOS_FS_ATTR_TRUNCATE = 1 << 0,
    KAOS_FS_SESSION_BY_ID = 1 << 0, /* to a server */
    KAOS_FS_ROOT_NO_FLOOR = 1 << 0,
    KAOS_FS_STOP_EVEN_IF = 1 << 0,

    /* Ring operations. */
    KAOS_FS_OP_READ = 1,
    KAOS_FS_OP_WRITE = 2,
    KAOS_FS_OP_APPEND = 3,
    KAOS_FS_OP_READDIR = 4,
    KAOS_FS_OP_SYNC = 5,
    KAOS_FS_OP_READ_ATTR = 6,
    KAOS_FS_OP_WRITE_ATTR = 7,
    KAOS_FS_SYNC_DATA_ONLY = 1 << 0,

    /* Calls to the vfs, on slot 4, and the flags of its sessions. */
    KAOS_VFS_PROBE = 1,
    KAOS_VFS_SESSION = 2,
    KAOS_VFS_CONNECT = 16,
    KAOS_VFS_NAMESPACE = 17,
    KAOS_VFS_CROSS = 18,
    KAOS_VFS_UP = 19,
    KAOS_VFS_MOUNT = 20,
    KAOS_VFS_UNMOUNT = 21,
    KAOS_VFS_VOLUMES = 22,
    KAOS_VFS_NOTICES = 23,
    KAOS_VFS_WATCH_MOUNTS = 24,
    KAOS_VFS_DISKS = 25,
    KAOS_VFS_PROBED = 26,
    KAOS_VFS_DEVICE = 27,
    KAOS_VFS_SERVING = 28, /* a server, on its own badge: the volume is mounted; PROBED's words */
    KAOS_VFS_RANGE = 29, /* a server whose disk's driver has ended: a badge for its blocks again */
    KAOS_VFS_SYSTEM = 1 << 0,
    KAOS_VFS_MAY_MOUNT = 1 << 1,
    KAOS_VFS_BY_ID = 1 << 2,
    KAOS_VFS_DEVICES = 1 << 3,

    /* A partition's state in DISKS. */
    KAOS_VFS_PART_NEW = 0,     /* nobody has looked yet */
    KAOS_VFS_PART_UNKNOWN = 1, /* no file system says that it is its own */
    KAOS_VFS_PART_KNOWN = 2,   /* one does; it is not mounted */
    KAOS_VFS_PART_MOUNTED = 3,
    KAOS_VFS_PART_GIVEN_UP = 4, /* its server ended too often */
    KAOS_VFS_PART_GONE = 5,     /* with its disk */

	/* Notices (LLD-06.6). A watch's flags: BeOS's B_WATCH_*, and Haiku's last two. */
    KAOS_FS_WATCH_NAME = 0x01,
    KAOS_FS_WATCH_STAT = 0x02,
    KAOS_FS_WATCH_ATTR = 0x04,
    KAOS_FS_WATCH_DIRECTORY = 0x08,
    KAOS_FS_WATCH_INTERIM_STAT = 0x20,
    KAOS_FS_WATCH_CHILDREN = 0x40,
    KAOS_FS_WATCH_FLAGS = 0x6F,
    /* kaos_fs_notice.opcode: BeOS's numbers, and two more. */
    KAOS_FS_NOTE_CREATED = 1,
    KAOS_FS_NOTE_REMOVED = 2,
    KAOS_FS_NOTE_MOVED = 3,
    KAOS_FS_NOTE_STAT = 4,
    KAOS_FS_NOTE_ATTR = 5,
    KAOS_FS_NOTE_MOUNTED = 6,
    KAOS_FS_NOTE_UNMOUNTED = 7,
    KAOS_FS_NOTE_OVERFLOW = 16,
    /* The query's directory is no more. */
    KAOS_FS_NOTE_QUERY_END = 17,
    /* .kind */
    KAOS_FS_NOTE_MONITOR = 0,
    KAOS_FS_NOTE_QUERY = 1,
    KAOS_FS_NOTE_VOLUMES = 2,
    /* .fields of a STAT: B_STAT_*. */
    KAOS_FS_STAT_MODE = 0x0001,
    KAOS_FS_STAT_UID = 0x0002,
    KAOS_FS_STAT_GID = 0x0004,
    KAOS_FS_STAT_SIZE = 0x0008,
    KAOS_FS_STAT_ACCESS_TIME = 0x0010,
    KAOS_FS_STAT_MODIFICATION_TIME = 0x0020,
    KAOS_FS_STAT_CREATION_TIME = 0x0040,
    KAOS_FS_STAT_CHANGE_TIME = 0x0080,
    KAOS_FS_STAT_INTERIM_UPDATE = 0x1000,
    /* .fields of an ATTR: its cause. */
    KAOS_FS_ATTR_CREATED = 1,
    KAOS_FS_ATTR_REMOVED = 2,
    KAOS_FS_ATTR_CHANGED = 5,
    KAOS_FS_NOTICE_VERSION = 1,
    KAOS_FS_NOTICE_SLOTS = 2048,
    KAOS_FS_WATCHES_PER_SESSION = 4096,
    KAOS_FS_WATCHES = 32768,

    /* The vfs's own volumes (section 4.10). */
    KAOS_VOLUME_ROOT = 1,
    KAOS_VOLUME_DEV = 2,
    KAOS_VOLUME_BOOTFS = 3,
    KAOS_VOLUME_FIRST_DISK = 4,
};

/* A place (word 4 of a call with text): bits 0-31 the length, 32-62 an offset, bit 63: in the
 * client's area of ring pair 0; else it follows from word 5 on. */
#define KAOS_FS_PLACE_IN_AREA (UINT64_C(1) << 63)
#define KAOS_FS_RING_REQUESTS UINT32_C(0x4B465231)    /* "KFR1" */
#define KAOS_FS_RING_COMPLETIONS UINT32_C(0x4B464331) /* "KFC1" */
#define KAOS_FS_RING_NOTICES UINT32_C(0x4B464E31)     /* "KFN1" */

/* A notice (LLD-06.6 section 3.2): this slot, and one more for each 64 bytes of its name. They
 * follow each other, round the end of the ring too. */
struct kaos_fs_notice {
	uint8_t opcode, kind, slots, name_length;
	uint32_t fields; /* KAOS_FS_STAT_*, or an attribute's cause */
	uint64_t cookie; /* of the watch or query */
	uint64_t ino;
	uint64_t directory; /* also "from", if moved */
	uint64_t to;        /* if moved; a mount: the volume; a query's CREATED: the token */
	uint64_t txn;
	uint32_t type; /* of the attribute */
	uint32_t volume;
	uint64_t reserved;
};

struct kaos_fs_request {
	uint64_t tag; /* the client's; comes back */
	uint16_t op, flags;
	uint32_t fid;
	uint64_t offset; /* in the file; READDIR: the cookie */
	uint32_t length;
	uint32_t area; /* WRITE, APPEND, WRITE_ATTR: in the client's area; others in the server's */
	uint32_t name, name_length; /* attributes: in the client's area */
	uint64_t reserved[3];
};
struct kaos_fs_completion {
	uint64_t tag;
	int32_t status; /* status_t */
	uint32_t count; /* bytes */
	uint64_t value; /* APPEND: the offset after it. READDIR: the next cookie, 0 at the end */
	uint64_t reserved;
};
struct kaos_fs_dirent {   /* and the name, padded to 8 with 0 */
	uint64_t ino, cookie; /* cookie: of the entry after this one */
	uint16_t size;        /* of the record */
	uint8_t type;         /* DT_* */
	uint8_t name_length;
	uint32_t reserved;
	uint64_t reserved1;
};

/* One pair's regions (section 3.4). The client's: the producer part of the requests, a page with
 * the consumer part of the completions, then its area. The server's: the producer part of the
 * completions, a page with the consumer part of the requests, then its area. */
static inline uint64_t kaos_fs_ring_bytes(uint64_t slot, uint64_t depth)
{
	return (KAOS_RING_OFF_SLOTS + slot * depth + 4095) & ~(uint64_t)4095;
}
static inline uint64_t kaos_fs_client_area(uint64_t depth) /* where it begins in the region */
{
	return kaos_fs_ring_bytes(sizeof(struct kaos_fs_request), depth) + 4096;
}
static inline uint64_t kaos_fs_server_area(uint64_t depth)
{
	return kaos_fs_ring_bytes(sizeof(struct kaos_fs_completion), depth) + 4096;
}

/* The state memory (section 3.5): what outlives a server. */
#define KAOS_FS_STATE_MAGIC UINT64_C(0x4B414F5346535431) /* "KAOSFST1" */
struct kaos_fs_state_header {                            /* 64 */
	uint64_t magic;
	uint32_t version, reserved;
	uint64_t mounts, durable_txn;
	uint64_t reserved1[4];
};
struct kaos_fs_state_session { /* 16 */
	uint64_t koid;
	uint32_t flags;
	uint32_t state; /* bits 0-15: 0 free, 1 used; bits 16-31 the times it was used */
};
struct kaos_fs_state_fid { /* 32 */
	uint64_t ino;          /* 0: free */
	uint64_t floor;
	uint64_t txn; /* the last transaction written through it; all ones: LOST;
	                 all ones but the last bit: a mapping may have stored more */
	uint32_t rights;
	uint16_t session, number;
};
struct kaos_fs_state_export { /* 32 */
	uint64_t ino;             /* or the directory; 0: free */
	uint64_t floor;
	uint32_t rights;
	uint8_t kind; /* 0 node, 1 entry */
	uint8_t name_length;
	uint16_t session;
	uint32_t name;   /* its slot */
	uint32_t serial; /* of this use of the record: in the badge */
};
enum {
	KAOS_FS_STATE_NAMES = 256, /* slots of 256 bytes, then more as needed */
	KAOS_FS_STATE_NAME_SIZE = 256,
};

#ifdef __cplusplus
}
#endif
KAOS_ABI_ASSERT(sizeof(struct kaos_fs_request) == 64, "LLD-06.2 section 3.4");
KAOS_ABI_ASSERT(sizeof(struct kaos_fs_completion) == 32, "LLD-06.2 section 3.4");
KAOS_ABI_ASSERT(sizeof(struct kaos_fs_dirent) == 32, "LLD-06.2 section 3.4");
KAOS_ABI_ASSERT(sizeof(struct kaos_fs_notice) == 64, "LLD-06.6 section 3.2");
KAOS_ABI_ASSERT(sizeof(struct kaos_fs_state_header) == 64, "LLD-06.2 section 3.5");
KAOS_ABI_ASSERT(sizeof(struct kaos_fs_state_session) == 16, "LLD-06.2 section 3.5");
KAOS_ABI_ASSERT(sizeof(struct kaos_fs_state_fid) == 32, "LLD-06.2 section 3.5");
KAOS_ABI_ASSERT(sizeof(struct kaos_fs_state_export) == 32, "LLD-06.2 section 3.5");

#endif
