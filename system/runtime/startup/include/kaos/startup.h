/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * The startup block (LLD-03.1 §2, §3): what a launcher tells a new team, in one sealed Memory.
 * Offsets count from the block's start; 0 is absent. startup.hpp reads and builds it.
 */
#ifndef KAOS_STARTUP_H
#define KAOS_STARTUP_H

#include <kaos/abi/types.h>
#include <stddef.h>

enum {
	KAOS_STARTUP_MAGIC = 0x4254534B, /* "KSTB" in memory order */
	KAOS_STARTUP_VERSION = 1,
	KAOS_STARTUP_SIZE_MAX = 2 * 1024 * 1024,
	KAOS_STARTUP_SLOTS_MAX = 1024,
	KAOS_STARTUP_SLOTS_FIXED = 16,
	KAOS_STARTUP_SEGMENTS_MAX = 6,
	KAOS_FIRST_STACK_SIZE = 8 * 1024 * 1024,
	KAOS_FIRST_STACK_GUARD = 64 * 1024,
	KAOS_EXIT_NOT_STARTED = 127,

	/* kaos_startup_header.flags */
	KAOS_STARTUP_TRUSTED_TOOL = 1 << 0,
	KAOS_STARTUP_SERVICE = 1 << 1,
	KAOS_STARTUP_BOOT = 1 << 2,

	/* The fixed slots (§3.3). */
	KAOS_SLOT_DOMAIN = 0,
	KAOS_SLOT_REGISTRAR = 1,
	KAOS_SLOT_LOADER = 2,
	KAOS_SLOT_SYSLOG = 3,
	KAOS_SLOT_VFS = 4,
	KAOS_SLOT_LOOKUP = 5,
	KAOS_SLOT_THREAD = 6,
	KAOS_SLOT_SCHED = 7,
	KAOS_SLOT_EXE_TEXT = 8,
	KAOS_SLOT_EXE_IMAGE = 9,
	KAOS_SLOT_EXE_FILE = 10,
	KAOS_SLOT_BOOTFS = 11,
	KAOS_SLOT_DEBUG = 12,

	KAOS_SLOT_CLAIMED_BY_LIBROOT = 1 << 0, /* kaos_startup_slot.flags */
	KAOS_MOUNT_CREATE = 1 << 0,            /* kaos_startup_mount.flags */

	/* kaos_startup_fd.kind */
	KAOS_FD_FILE = 1,
	KAOS_FD_DIRECTORY = 2,
	KAOS_FD_PIPE_READ = 3,
	KAOS_FD_PIPE_WRITE = 4,
	KAOS_FD_TERMINAL = 5,
	KAOS_FD_NULL = 6,
	KAOS_FD_SOCKET = 7,
	KAOS_FD_LOG = 8, /* the system's log; no slots */

	/* kaos_status_page.state */
	KAOS_STATE_STARTING = 0,
	KAOS_STATE_ENTERED = 1,
	KAOS_STATE_FAILED = 2,
	KAOS_STATUS_TEXT_MAX = 1024,
};

struct kaos_startup_header {
	uint32_t magic;          /* +0 */
	uint32_t abi_version;    /* +4   the launcher's */
	uint16_t version;        /* +8 */
	uint16_t header_size;    /* +10 */
	uint32_t total_size;     /* +12 */
	uint32_t flags;          /* +16  KAOS_STARTUP_* */
	uint16_t slot_count;     /* +20 */
	uint16_t mount_count;    /* +22 */
	uint16_t fd_count;       /* +24 */
	uint16_t segment_count;  /* +26 */
	uint32_t argc;           /* +28 */
	uint32_t envc;           /* +32 */
	uint32_t slots_off;      /* +36 */
	uint32_t mounts_off;     /* +40 */
	uint32_t fds_off;        /* +44 */
	uint32_t segments_off;   /* +48 */
	uint32_t argv_off;       /* +52 */
	uint32_t envv_off;       /* +56 */
	uint32_t strings_off;    /* +60 */
	uint32_t strings_size;   /* +64 */
	uint32_t exe_path;       /* +68 */
	uint32_t cwd_path;       /* +72 */
	uint32_t signature;      /* +76 */
	uint32_t umask;          /* +80 */
	uint32_t launch_flags;   /* +84 */
	kaos_koid_t parent_team; /* +88 */
	int64_t process_group;   /* +96 */
	uint64_t signal_mask;    /* +104 */
	uint64_t signal_ignore;  /* +112 */
	uint64_t msg_page;       /* +120 */
	uint64_t stack_base;     /* +128 */
	uint64_t stack_size;     /* +136 */
	uint64_t loader_base;    /* +144 */
	uint64_t exe_image;      /* +152 */
	uint64_t exe_entry;      /* +160 */
	uint8_t exe_digest[32];  /* +168 */
	uint8_t random[32];      /* +200 */
	uint64_t status_page;    /* +232 */
	uint8_t reserved[16];    /* +240 */
};
KAOS_ABI_SIZE(struct kaos_startup_header, 256);
KAOS_ABI_OFFSET(struct kaos_startup_header, total_size, 12);
KAOS_ABI_OFFSET(struct kaos_startup_header, slot_count, 20);
KAOS_ABI_OFFSET(struct kaos_startup_header, argc, 28);
KAOS_ABI_OFFSET(struct kaos_startup_header, slots_off, 36);
KAOS_ABI_OFFSET(struct kaos_startup_header, strings_off, 60);
KAOS_ABI_OFFSET(struct kaos_startup_header, exe_path, 68);
KAOS_ABI_OFFSET(struct kaos_startup_header, parent_team, 88);
KAOS_ABI_OFFSET(struct kaos_startup_header, msg_page, 120);
KAOS_ABI_OFFSET(struct kaos_startup_header, exe_image, 152);
KAOS_ABI_OFFSET(struct kaos_startup_header, exe_digest, 168);
KAOS_ABI_OFFSET(struct kaos_startup_header, random, 200);
KAOS_ABI_OFFSET(struct kaos_startup_header, status_page, 232);

struct kaos_startup_slot {
	kaos_handle_t handle; /* +0  0: empty */
	uint32_t name;        /* +8 */
	uint8_t kind;         /* +12 KAOS_KIND_* */
	uint8_t flags;        /* +13 */
	uint16_t reserved;    /* +14 */
	uint64_t aux;         /* +16 */
};
KAOS_ABI_SIZE(struct kaos_startup_slot, 24);
KAOS_ABI_OFFSET(struct kaos_startup_slot, kind, 12);
KAOS_ABI_OFFSET(struct kaos_startup_slot, aux, 16);

struct kaos_startup_mount {
	uint32_t path;     /* +0 */
	uint16_t slot;     /* +4 */
	uint16_t flags;    /* +6 */
	uint32_t rights;   /* +8 */
	uint32_t reserved; /* +12 */
	uint64_t volume;   /* +16 */
};
KAOS_ABI_SIZE(struct kaos_startup_mount, 24);
KAOS_ABI_OFFSET(struct kaos_startup_mount, slot, 4);
KAOS_ABI_OFFSET(struct kaos_startup_mount, rights, 8);
KAOS_ABI_OFFSET(struct kaos_startup_mount, volume, 16);

struct kaos_startup_fd {
	uint32_t fd;           /* +0 */
	uint16_t kind;         /* +4  KAOS_FD_* */
	uint16_t slot;         /* +6 */
	uint16_t slots;        /* +8 */
	uint16_t reserved0;    /* +10 */
	uint32_t record;       /* +12 equal: one open-file record */
	uint64_t offset;       /* +16 */
	uint32_t status_flags; /* +24 */
	uint32_t reserved1;    /* +28 */
};
KAOS_ABI_SIZE(struct kaos_startup_fd, 32);
KAOS_ABI_OFFSET(struct kaos_startup_fd, record, 12);
KAOS_ABI_OFFSET(struct kaos_startup_fd, offset, 16);
KAOS_ABI_OFFSET(struct kaos_startup_fd, status_flags, 24);

/* A segment of an image, as the loader service describes it (LLD-03.3 §3.3). */
struct kaos_image_segment {
	uint64_t vaddr;    /* +0 */
	uint32_t filesz;   /* +8 */
	uint32_t memsz;    /* +12 */
	uint32_t page;     /* +16 first page in its memory */
	uint8_t prot;      /* +20 KAOS_PROT_* */
	uint8_t memory;    /* +21 0 text, 1 image */
	uint16_t reserved; /* +22 */
};
KAOS_ABI_SIZE(struct kaos_image_segment, 24);
KAOS_ABI_OFFSET(struct kaos_image_segment, page, 16);
KAOS_ABI_OFFSET(struct kaos_image_segment, prot, 20);
KAOS_ABI_OFFSET(struct kaos_image_segment, memory, 21);

struct kaos_status_page {
	uint32_t state;     /* +0 */
	uint32_t error;     /* +4 */
	uint32_t stage;     /* +8 */
	uint32_t text_size; /* +12 */
	char text[KAOS_STATUS_TEXT_MAX];
};
KAOS_ABI_SIZE(struct kaos_status_page, 1040);

#if defined(__KAOS__)
#ifdef __cplusplus
extern "C" {
#endif
/* libroot's, for the system's servers and libraries: the block this team was started with */
const void* __kaos_startup(void);
/* And the team's one kaos::fs::Namespace, whose size says that both know the same one. Null: there
 * is no file system. */
void* __kaos_namespace(size_t size);
#ifdef __cplusplus
}
#endif
#endif

#endif /* KAOS_STARTUP_H */
