/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * The platform report (LLD-01.6 §3.4): a read-only Memory the kernel gives init, four pages,
 * little-endian. A header, then entry_count entries of entry_size bytes. Plain C: user programs
 * include it too.
 */
#ifndef KAOS_ABI_REPORT_H
#define KAOS_ABI_REPORT_H

#include <stdint.h>

#define KAOS_REPORT_MAGIC 0x31545052534F414Bull /* "KAOSRPT1" read as a little-endian u64 */
#define KAOS_REPORT_VERSION 1u
#define KAOS_REPORT_PAGES 4u
#define KAOS_REPORT_MAX_ENTRIES 255u
#define KAOS_REPORT_TRUNCATED 0xFFFFu /* the kind of the last entry when more were dropped */
#define KAOS_REPORT_TEXT 40u

/* Severity */
#define KAOS_REPORT_INFO 0u
#define KAOS_REPORT_DEGRADED 1u
#define KAOS_REPORT_UNSUPPORTED 2u
#define KAOS_REPORT_ERROR 3u

/* ReportKind (LLD-01.6 §3.4 table) */
#define KAOS_REPORT_VM_MODE 1u
#define KAOS_REPORT_RAM 2u
#define KAOS_REPORT_RAM_DROPPED 3u
#define KAOS_REPORT_RESERVED_IGNORED 4u
#define KAOS_REPORT_HART 5u
#define KAOS_REPORT_HART_EXCLUDED 6u
#define KAOS_REPORT_HART_OVER_LIMIT 7u
#define KAOS_REPORT_EXT_ABSENT 8u
#define KAOS_REPORT_EXT_PROBED 9u
#define KAOS_REPORT_EXT_ASSUMED 10u
#define KAOS_REPORT_CBO_BLOCK 11u
#define KAOS_REPORT_VLENB 12u
#define KAOS_REPORT_ASID_BITS 13u
#define KAOS_REPORT_INTC 14u
#define KAOS_REPORT_INTC_REJECTED 15u
#define KAOS_REPORT_TIMER 16u
#define KAOS_REPORT_SBI 17u
#define KAOS_REPORT_SBI_EXT_ABSENT 18u
#define KAOS_REPORT_IOMMU 19u
#define KAOS_REPORT_ENTROPY 20u
#define KAOS_REPORT_CONSOLE 21u
#define KAOS_REPORT_CMDLINE_TRUNCATED 22u
#define KAOS_REPORT_INITRD 23u
#define KAOS_REPORT_LOTTERY 24u
#define KAOS_REPORT_HART_START_FAILED 25u
#define KAOS_REPORT_PANIC_RECORD 26u
/* LLD-01.6 §4.12 names these two without numbering them: */
#define KAOS_REPORT_IRQ_TYPE_CONFLICT 27u /* source, first type, second type */
#define KAOS_REPORT_IRQ_SPECS_DROPPED 28u /* -, specifiers dropped, MAX_IRQ_SPECS */
#define KAOS_REPORT_PROP_IGNORED 29u      /* node offset, count of malformed properties, 0 */

struct kaos_report_header {   /* 64 bytes */
    uint64_t magic;            /* 0 */
    uint32_t version;          /* 8 */
    uint32_t header_size;      /* 12 */
    uint32_t entry_size;       /* 16 */
    uint32_t entry_count;      /* 20 */
    uint64_t boot_ns;          /* 24 */
    uint8_t vm_mode;           /* 32 */
    uint8_t intc;              /* 33 */
    uint8_t credited_entropy;  /* 34 */
    uint8_t pad[5];            /* 35 */
    uint32_t cores_started;    /* 40 */
    uint32_t harts_seen;       /* 44 */
    uint64_t reserved[2];      /* 48 */
};

struct kaos_report_entry {    /* 64 bytes */
    uint16_t kind;             /* 0 */
    uint8_t severity;          /* 2 */
    uint8_t pad;               /* 3 */
    uint32_t subject;          /* 4 */
    uint64_t a;                /* 8 */
    uint64_t b;                /* 16 */
    char text[KAOS_REPORT_TEXT]; /* 24 */
};

#if defined(__cplusplus)
static_assert(sizeof(struct kaos_report_header) == 64, "report header");
static_assert(sizeof(struct kaos_report_entry) == 64, "report entry");
static_assert(__builtin_offsetof(struct kaos_report_header, cores_started) == 40, "report header");
static_assert(__builtin_offsetof(struct kaos_report_entry, text) == 24, "report entry");
static_assert(64 + 255 * 64 <= 4 * 4096, "report pages");
#else
_Static_assert(sizeof(struct kaos_report_header) == 64, "report header");
_Static_assert(sizeof(struct kaos_report_entry) == 64, "report entry");
_Static_assert(__builtin_offsetof(struct kaos_report_header, cores_started) == 40, "report header");
_Static_assert(__builtin_offsetof(struct kaos_report_entry, text) == 24, "report entry");
#endif

#endif /* KAOS_ABI_REPORT_H */
