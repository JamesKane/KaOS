/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * The platform report (LLD-01.6 §3.4): a read-only Memory the kernel gives init, four pages,
 * little-endian. A header, then entry_count entries of entry_size bytes. Plain C: user programs
 * include it too. LLD-02.1 §5.1 calls this header platform.h.
 */
#ifndef KAOS_ABI_REPORT_H
#define KAOS_ABI_REPORT_H

#include "types.h"

#define KAOS_REPORT_MAGIC 0x31545052534F414Bull /* "KAOSRPT1" read as a little-endian u64 */

enum {
	KAOS_REPORT_VERSION = 1,
	KAOS_REPORT_PAGES = 4,
	KAOS_REPORT_MAX_ENTRIES = 255,
	KAOS_REPORT_TRUNCATED = 0xFFFF, /* the kind of the last entry when more were dropped */
	KAOS_REPORT_TEXT = 40,
	/* Severity */
	KAOS_REPORT_INFO = 0,
	KAOS_REPORT_DEGRADED = 1,
	KAOS_REPORT_UNSUPPORTED = 2,
	KAOS_REPORT_ERROR = 3,
	/* ReportKind (LLD-01.6 §3.4 table) */
	KAOS_REPORT_VM_MODE = 1,
	KAOS_REPORT_RAM = 2,
	KAOS_REPORT_RAM_DROPPED = 3,
	KAOS_REPORT_RESERVED_IGNORED = 4,
	KAOS_REPORT_HART = 5,
	KAOS_REPORT_HART_EXCLUDED = 6,
	KAOS_REPORT_HART_OVER_LIMIT = 7,
	KAOS_REPORT_EXT_ABSENT = 8,
	KAOS_REPORT_EXT_PROBED = 9,
	KAOS_REPORT_EXT_ASSUMED = 10,
	KAOS_REPORT_CBO_BLOCK = 11,
	KAOS_REPORT_VLENB = 12,
	KAOS_REPORT_ASID_BITS = 13,
	KAOS_REPORT_INTC = 14,
	KAOS_REPORT_INTC_REJECTED = 15,
	KAOS_REPORT_TIMER = 16,
	KAOS_REPORT_SBI = 17,
	KAOS_REPORT_SBI_EXT_ABSENT = 18,
	KAOS_REPORT_IOMMU = 19,
	KAOS_REPORT_ENTROPY = 20,
	KAOS_REPORT_CONSOLE = 21,
	KAOS_REPORT_CMDLINE_TRUNCATED = 22,
	KAOS_REPORT_INITRD = 23,
	KAOS_REPORT_LOTTERY = 24,
	KAOS_REPORT_HART_START_FAILED = 25,
	KAOS_REPORT_PANIC_RECORD = 26,
	/* LLD-01.6 §4.12 names these two without numbering them: */
	KAOS_REPORT_IRQ_TYPE_CONFLICT = 27, /* source, first type, second type */
	KAOS_REPORT_IRQ_SPECS_DROPPED = 28, /* -, specifiers dropped, MAX_IRQ_SPECS */
	KAOS_REPORT_PROP_IGNORED = 29,      /* node offset, count of malformed properties, 0 */
	KAOS_REPORT_ARENA = 30,             /* object kind, capacity in slots, bytes committed */
	KAOS_REPORT_OBJECTS = 31,           /* -, bytes committed by every arena, pin headroom */
	KAOS_REPORT_OPTION_IGNORED = 32,    /* -, 0, 0: a kaos.* option or property not usable */
};

struct kaos_report_header {
	uint64_t magic;           /* +0  KAOS_REPORT_MAGIC */
	uint32_t version;         /* +8 */
	uint32_t header_size;     /* +12 */
	uint32_t entry_size;      /* +16 */
	uint32_t entry_count;     /* +20 */
	uint64_t boot_ns;         /* +24 */
	uint8_t vm_mode;          /* +32 */
	uint8_t intc;             /* +33 */
	uint8_t credited_entropy; /* +34 */
	uint8_t pad[5];           /* +35 */
	uint32_t cores_started;   /* +40 */
	uint32_t harts_seen;      /* +44 */
	uint64_t reserved[2];     /* +48 */
};

struct kaos_report_entry {
	uint16_t kind;               /* +0  KAOS_REPORT_<kind> */
	uint8_t severity;            /* +2 */
	uint8_t pad;                 /* +3 */
	uint32_t subject;            /* +4 */
	uint64_t a;                  /* +8 */
	uint64_t b;                  /* +16 */
	char text[KAOS_REPORT_TEXT]; /* +24 */
};

KAOS_ABI_SIZE(struct kaos_report_header, 64);
KAOS_ABI_OFFSET(struct kaos_report_header, magic, 0);
KAOS_ABI_OFFSET(struct kaos_report_header, version, 8);
KAOS_ABI_OFFSET(struct kaos_report_header, header_size, 12);
KAOS_ABI_OFFSET(struct kaos_report_header, entry_size, 16);
KAOS_ABI_OFFSET(struct kaos_report_header, entry_count, 20);
KAOS_ABI_OFFSET(struct kaos_report_header, boot_ns, 24);
KAOS_ABI_OFFSET(struct kaos_report_header, vm_mode, 32);
KAOS_ABI_OFFSET(struct kaos_report_header, intc, 33);
KAOS_ABI_OFFSET(struct kaos_report_header, credited_entropy, 34);
KAOS_ABI_OFFSET(struct kaos_report_header, pad, 35);
KAOS_ABI_OFFSET(struct kaos_report_header, cores_started, 40);
KAOS_ABI_OFFSET(struct kaos_report_header, harts_seen, 44);
KAOS_ABI_OFFSET(struct kaos_report_header, reserved, 48);
KAOS_ABI_SIZE(struct kaos_report_entry, 64);
KAOS_ABI_OFFSET(struct kaos_report_entry, kind, 0);
KAOS_ABI_OFFSET(struct kaos_report_entry, severity, 2);
KAOS_ABI_OFFSET(struct kaos_report_entry, pad, 3);
KAOS_ABI_OFFSET(struct kaos_report_entry, subject, 4);
KAOS_ABI_OFFSET(struct kaos_report_entry, a, 8);
KAOS_ABI_OFFSET(struct kaos_report_entry, b, 16);
KAOS_ABI_OFFSET(struct kaos_report_entry, text, 24);
KAOS_ABI_ASSERT(64 + KAOS_REPORT_MAX_ENTRIES * 64 <= KAOS_REPORT_PAGES * 4096,
                "the report fits its pages");

#endif /* KAOS_ABI_REPORT_H */
