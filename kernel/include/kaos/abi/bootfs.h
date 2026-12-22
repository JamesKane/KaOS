/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * The boot image's on-disk layout (LLD-01.7 §2-§3, which specifies it and its rules). init
 * reads the image through a read-only Memory (kaos_start_info.bootfs). Little-endian.
 */
#ifndef KAOS_ABI_BOOTFS_H
#define KAOS_ABI_BOOTFS_H

#include "types.h"

#define KAOS_BOOTFS_MAGIC 0x544F4F42534F414Bull /* "KAOSBOOT" in file order */
#define KAOS_BOOTFS_MAX_META 0x400000ull        /* 4 MiB: header, tables and blob */
#define KAOS_BOOTFS_MAX_IMAGE 0x40000000ull     /* 1 GiB */

enum {
	KAOS_BOOTFS_VERSION = 1,
	KAOS_BOOTFS_PAGE = 4096,
	KAOS_BOOTFS_HEADER_SIZE = 128,
	KAOS_BOOTFS_ENTRY_SIZE = 64,
	KAOS_BOOTFS_ATTR_SIZE = 32,
	KAOS_BOOTFS_MAX_ENTRIES = 16384,
	KAOS_BOOTFS_MAX_ATTRS = 65536,
	KAOS_BOOTFS_MAX_PATH = 255,
	KAOS_BOOTFS_MAX_ATTR_NAME = 255,
	KAOS_BOOTFS_MAX_ATTR_VALUE = 65536,
	KAOS_BOOTFS_DIGEST_SIZE = 32, /* BLAKE3-256 */

	KAOS_BOOTFS_EXEC = 1 << 0, /* entry flags; bits 3-15 zero */
	KAOS_BOOTFS_CONFIG = 1 << 1,
	KAOS_BOOTFS_INIT = 1 << 2, /* the first program: one entry at most, with EXEC */

	/* Attribute type codes (BeOS's; HLD-11 owns the list). */
	KAOS_BOOTFS_TYPE_MIME_STRING = 0x4D494D53, /* 'MIMS' */
	KAOS_BOOTFS_TYPE_STRING = 0x43535452,      /* 'CSTR' */
	KAOS_BOOTFS_TYPE_INT32 = 0x4C4F4E47,       /* 'LONG' */
	KAOS_BOOTFS_TYPE_INT64 = 0x4C4C4E47,       /* 'LLNG' */
	KAOS_BOOTFS_TYPE_RAW = 0x52415754,         /* 'RAWT' */
};

struct kaos_bootfs_header {
	uint64_t magic;         /* +0   KAOS_BOOTFS_MAGIC */
	uint32_t version;       /* +8   1 */
	uint32_t header_size;   /* +12  128 */
	uint32_t page_size;     /* +16  4096 */
	uint32_t flags;         /* +20  0 */
	uint32_t entry_count;   /* +24  1..16384 */
	uint32_t attr_count;    /* +28  <= 65536 */
	uint64_t dir_offset;    /* +32  128 */
	uint64_t attr_offset;   /* +40  128 + 64 * entry_count */
	uint64_t blob_offset;   /* +48  attr_offset + 32 * attr_count */
	uint64_t blob_size;     /* +56 */
	uint64_t data_offset;   /* +64  round_up(blob end, 4096), <= 4 MiB */
	uint64_t total_size;    /* +72  4096-aligned, <= 1 GiB */
	uint64_t meta_checksum; /* +80  XXH64 (seed 0) of [0, data_offset), this field as zero */
	uint8_t build_id[16];   /* +88  informational */
	uint8_t reserved[24];   /* +104 */
};
KAOS_ABI_SIZE(struct kaos_bootfs_header, 128);
KAOS_ABI_OFFSET(struct kaos_bootfs_header, magic, 0);
KAOS_ABI_OFFSET(struct kaos_bootfs_header, version, 8);
KAOS_ABI_OFFSET(struct kaos_bootfs_header, header_size, 12);
KAOS_ABI_OFFSET(struct kaos_bootfs_header, page_size, 16);
KAOS_ABI_OFFSET(struct kaos_bootfs_header, flags, 20);
KAOS_ABI_OFFSET(struct kaos_bootfs_header, entry_count, 24);
KAOS_ABI_OFFSET(struct kaos_bootfs_header, attr_count, 28);
KAOS_ABI_OFFSET(struct kaos_bootfs_header, dir_offset, 32);
KAOS_ABI_OFFSET(struct kaos_bootfs_header, attr_offset, 40);
KAOS_ABI_OFFSET(struct kaos_bootfs_header, blob_offset, 48);
KAOS_ABI_OFFSET(struct kaos_bootfs_header, blob_size, 56);
KAOS_ABI_OFFSET(struct kaos_bootfs_header, data_offset, 64);
KAOS_ABI_OFFSET(struct kaos_bootfs_header, total_size, 72);
KAOS_ABI_OFFSET(struct kaos_bootfs_header, meta_checksum, 80);
KAOS_ABI_OFFSET(struct kaos_bootfs_header, build_id, 88);
KAOS_ABI_OFFSET(struct kaos_bootfs_header, reserved, 104);

/* Entries are sorted by name bytes; names are unique; the files tile the data area. */
struct kaos_bootfs_entry {
	uint64_t data_offset; /* +0  4096-aligned */
	uint64_t size;        /* +8  bytes; 0 allowed */
	uint32_t name_offset; /* +16 into the blob */
	uint16_t name_len;    /* +20 1..255 */
	uint16_t flags;       /* +22 KAOS_BOOTFS_EXEC, _CONFIG, _INIT */
	uint32_t attr_first;  /* +24 */
	uint16_t attr_count;  /* +28 */
	uint16_t reserved;    /* +30 */
	uint8_t digest[32];   /* +32 BLAKE3-256 of the file */
};
KAOS_ABI_SIZE(struct kaos_bootfs_entry, 64);
KAOS_ABI_OFFSET(struct kaos_bootfs_entry, data_offset, 0);
KAOS_ABI_OFFSET(struct kaos_bootfs_entry, size, 8);
KAOS_ABI_OFFSET(struct kaos_bootfs_entry, name_offset, 16);
KAOS_ABI_OFFSET(struct kaos_bootfs_entry, name_len, 20);
KAOS_ABI_OFFSET(struct kaos_bootfs_entry, flags, 22);
KAOS_ABI_OFFSET(struct kaos_bootfs_entry, attr_first, 24);
KAOS_ABI_OFFSET(struct kaos_bootfs_entry, attr_count, 28);
KAOS_ABI_OFFSET(struct kaos_bootfs_entry, reserved, 30);
KAOS_ABI_OFFSET(struct kaos_bootfs_entry, digest, 32);

struct kaos_bootfs_attr {
	uint32_t name_offset;  /* +0  into the blob */
	uint16_t name_len;     /* +4  1..255 */
	uint16_t reserved;     /* +6 */
	uint32_t type;         /* +8  KAOS_BOOTFS_TYPE_* */
	uint32_t value_size;   /* +12 <= 64 KiB; INT32 exactly 4, INT64 exactly 8 */
	uint64_t value_offset; /* +16 into the blob */
	uint64_t reserved2;    /* +24 */
};
KAOS_ABI_SIZE(struct kaos_bootfs_attr, 32);
KAOS_ABI_OFFSET(struct kaos_bootfs_attr, name_offset, 0);
KAOS_ABI_OFFSET(struct kaos_bootfs_attr, name_len, 4);
KAOS_ABI_OFFSET(struct kaos_bootfs_attr, reserved, 6);
KAOS_ABI_OFFSET(struct kaos_bootfs_attr, type, 8);
KAOS_ABI_OFFSET(struct kaos_bootfs_attr, value_size, 12);
KAOS_ABI_OFFSET(struct kaos_bootfs_attr, value_offset, 16);
KAOS_ABI_OFFSET(struct kaos_bootfs_attr, reserved2, 24);

#endif /* KAOS_ABI_BOOTFS_H */
