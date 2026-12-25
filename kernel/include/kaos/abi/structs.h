/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * Structures passed by pointer (LLD-02.1 §3.6), but the hardware ones (hw.h) and the start
 * structures (start.h). Little-endian, naturally aligned (8 for each); reserved fields are
 * zero and checked.
 */
#ifndef KAOS_ABI_STRUCTS_H
#define KAOS_ABI_STRUCTS_H

#include "types.h"

struct kaos_thread_args {
	kaos_handle_t sched;      /* +0   Sched_Context with BIND */
	uint64_t pc;              /* +8   entry */
	uint64_t sp;              /* +16  16-aligned */
	uint64_t tp;              /* +24 */
	uint64_t arg0;            /* +32  a0 at entry */
	uint64_t arg1;            /* +40  a1 at entry */
	kaos_handle_t msg_memory; /* +48  0 = no message page */
	uint64_t msg_page;        /* +56  page index in msg_memory */
	uint32_t flags;           /* +64  0 in ABI 1 */
	uint32_t reserved0;       /* +68 */
	char name[32];            /* +72  NUL-padded, not necessarily NUL-terminated */
	uint64_t exit_word;       /* +104 user VA of the exit word, 0 = none */
};
KAOS_ABI_SIZE(struct kaos_thread_args, 112);
KAOS_ABI_OFFSET(struct kaos_thread_args, sched, 0);
KAOS_ABI_OFFSET(struct kaos_thread_args, pc, 8);
KAOS_ABI_OFFSET(struct kaos_thread_args, sp, 16);
KAOS_ABI_OFFSET(struct kaos_thread_args, tp, 24);
KAOS_ABI_OFFSET(struct kaos_thread_args, arg0, 32);
KAOS_ABI_OFFSET(struct kaos_thread_args, arg1, 40);
KAOS_ABI_OFFSET(struct kaos_thread_args, msg_memory, 48);
KAOS_ABI_OFFSET(struct kaos_thread_args, msg_page, 56);
KAOS_ABI_OFFSET(struct kaos_thread_args, flags, 64);
KAOS_ABI_OFFSET(struct kaos_thread_args, reserved0, 68);
KAOS_ABI_OFFSET(struct kaos_thread_args, name, 72);
KAOS_ABI_OFFSET(struct kaos_thread_args, exit_word, 104);

enum {
	KAOS_THREAD_CREATED = 0,
	KAOS_THREAD_READY = 1,
	KAOS_THREAD_RUNNING = 2,
	KAOS_THREAD_BLOCKED = 3,
	KAOS_THREAD_PARKED = 4,
	KAOS_THREAD_EXITED = 5,
	KAOS_WAIT_NONE = 0,
	KAOS_WAIT_RESTARTABLE = 1,
	KAOS_WAIT_COMMITTED = 2,
	KAOS_DOMAIN_LIVE = 0,
	KAOS_DOMAIN_DYING = 1,
	KAOS_DOMAIN_DEAD = 2,
};

struct kaos_thread_info {
	kaos_koid_t koid;           /* +0 */
	kaos_koid_t domain_koid;    /* +8 */
	int64_t exit_code;          /* +16 valid in EXITED */
	uint64_t cpu_time_ns;       /* +24 */
	uint64_t wait_serial;       /* +32 0 until built */
	uint32_t state;             /* +40 KAOS_THREAD_* */
	uint32_t wait_kind;         /* +44 KAOS_WAIT_* */
	uint32_t stop_count;        /* +48 */
	uint8_t priority;           /* +52 base */
	uint8_t effective_priority; /* +53 after lending (P2) */
	uint16_t last_core;         /* +54 */
	char name[32];              /* +56 */
};
KAOS_ABI_SIZE(struct kaos_thread_info, 88);
KAOS_ABI_OFFSET(struct kaos_thread_info, koid, 0);
KAOS_ABI_OFFSET(struct kaos_thread_info, domain_koid, 8);
KAOS_ABI_OFFSET(struct kaos_thread_info, exit_code, 16);
KAOS_ABI_OFFSET(struct kaos_thread_info, cpu_time_ns, 24);
KAOS_ABI_OFFSET(struct kaos_thread_info, wait_serial, 32);
KAOS_ABI_OFFSET(struct kaos_thread_info, state, 40);
KAOS_ABI_OFFSET(struct kaos_thread_info, wait_kind, 44);
KAOS_ABI_OFFSET(struct kaos_thread_info, stop_count, 48);
KAOS_ABI_OFFSET(struct kaos_thread_info, priority, 52);
KAOS_ABI_OFFSET(struct kaos_thread_info, effective_priority, 53);
KAOS_ABI_OFFSET(struct kaos_thread_info, last_core, 54);
KAOS_ABI_OFFSET(struct kaos_thread_info, name, 56);

struct kaos_domain_info {
	kaos_koid_t koid;        /* +0 */
	int64_t exit_code;       /* +8  valid in DEAD */
	uint32_t state;          /* +16 KAOS_DOMAIN_* */
	uint32_t live_threads;   /* +20 */
	uint32_t authorities;    /* +24 kaos_auth_t */
	uint32_t stop_count;     /* +28 (P2) */
	uint64_t frames_used;    /* +32 */
	uint64_t frames_reserve; /* +40 0 until budgets (P2) */
	uint64_t frames_limit;   /* +48 0 = unlimited */
	uint32_t has_interposer; /* +56 P2 */
	uint32_t reserved;       /* +60 */
};
KAOS_ABI_SIZE(struct kaos_domain_info, 64);
KAOS_ABI_OFFSET(struct kaos_domain_info, koid, 0);
KAOS_ABI_OFFSET(struct kaos_domain_info, exit_code, 8);
KAOS_ABI_OFFSET(struct kaos_domain_info, state, 16);
KAOS_ABI_OFFSET(struct kaos_domain_info, live_threads, 20);
KAOS_ABI_OFFSET(struct kaos_domain_info, authorities, 24);
KAOS_ABI_OFFSET(struct kaos_domain_info, stop_count, 28);
KAOS_ABI_OFFSET(struct kaos_domain_info, frames_used, 32);
KAOS_ABI_OFFSET(struct kaos_domain_info, frames_reserve, 40);
KAOS_ABI_OFFSET(struct kaos_domain_info, frames_limit, 48);
KAOS_ABI_OFFSET(struct kaos_domain_info, has_interposer, 56);
KAOS_ABI_OFFSET(struct kaos_domain_info, reserved, 60);

struct kaos_cap_info {
	kaos_koid_t koid;     /* +0 */
	kaos_rights_t rights; /* +8 */
	uint8_t kind;         /* +12 KAOS_KIND_* */
	uint8_t reserved0[3]; /* +13 */
	uint64_t aux0;        /* +16 Memory: pages; Domain, Lease: state; Doorbell: KAOS_WS_* */
	uint64_t aux1; /* +24 Memory: KAOS_MEM_* flags; Signal: mode; Stream: KAOS_STREAM_AUX1_* */
};
KAOS_ABI_SIZE(struct kaos_cap_info, 32);
KAOS_ABI_OFFSET(struct kaos_cap_info, koid, 0);
KAOS_ABI_OFFSET(struct kaos_cap_info, rights, 8);
KAOS_ABI_OFFSET(struct kaos_cap_info, kind, 12);
KAOS_ABI_OFFSET(struct kaos_cap_info, reserved0, 13);
KAOS_ABI_OFFSET(struct kaos_cap_info, aux0, 16);
KAOS_ABI_OFFSET(struct kaos_cap_info, aux1, 24);

struct kaos_sched_config {
	uint8_t kind;          /* +0  KAOS_SCHED_FIXED, _TIMESHARE, _DEADLINE (P2) */
	uint8_t priority;      /* +1  192+ needs REALTIME */
	uint8_t hint;          /* +2  KAOS_SCHED_HINT_* (P4) */
	uint8_t reserved0;     /* +3 */
	uint32_t class_mask;   /* +4  0 = any class (P4) */
	uint64_t quantum_ns;   /* +8  0 = kernel default (4 ms) */
	uint64_t budget_ns;    /* +16 per period; 0 = unlimited */
	uint64_t period_ns;    /* +24 0 iff budget_ns == 0 */
	uint64_t deadline_ns;  /* +32 DEADLINE only (P2) */
	uint64_t isa_need;     /* +40 KAOS_ISA_* (P4) */
	uint64_t reserved1[2]; /* +48 */
};
KAOS_ABI_SIZE(struct kaos_sched_config, 64);
KAOS_ABI_OFFSET(struct kaos_sched_config, kind, 0);
KAOS_ABI_OFFSET(struct kaos_sched_config, priority, 1);
KAOS_ABI_OFFSET(struct kaos_sched_config, hint, 2);
KAOS_ABI_OFFSET(struct kaos_sched_config, reserved0, 3);
KAOS_ABI_OFFSET(struct kaos_sched_config, class_mask, 4);
KAOS_ABI_OFFSET(struct kaos_sched_config, quantum_ns, 8);
KAOS_ABI_OFFSET(struct kaos_sched_config, budget_ns, 16);
KAOS_ABI_OFFSET(struct kaos_sched_config, period_ns, 24);
KAOS_ABI_OFFSET(struct kaos_sched_config, deadline_ns, 32);
KAOS_ABI_OFFSET(struct kaos_sched_config, isa_need, 40);
KAOS_ABI_OFFSET(struct kaos_sched_config, reserved1, 48);

enum {
	KAOS_WAIT_EVENT_DEAD = 1 << 0, /* kaos_wait_event.flags: the source was destroyed */
};

struct kaos_wait_event {
	uint64_t cookie;       /* +0  from waitset_watch */
	uint64_t bits;         /* +8  KAOS_WS_* */
	uint32_t kind;         /* +16 the source's KAOS_KIND_* */
	uint32_t flags;        /* +20 KAOS_WAIT_EVENT_DEAD */
	uint64_t timestamp_ns; /* +24 Line: the interrupt's time; else 0 */
};
KAOS_ABI_SIZE(struct kaos_wait_event, 32);
KAOS_ABI_OFFSET(struct kaos_wait_event, cookie, 0);
KAOS_ABI_OFFSET(struct kaos_wait_event, bits, 8);
KAOS_ABI_OFFSET(struct kaos_wait_event, kind, 16);
KAOS_ABI_OFFSET(struct kaos_wait_event, flags, 20);
KAOS_ABI_OFFSET(struct kaos_wait_event, timestamp_ns, 24);

enum {
	KAOS_ATTACH_DEVICE_READS = 1 << 0, /* kaos_attach_req.direction */
	KAOS_ATTACH_DEVICE_WRITES = 1 << 1,
};

struct kaos_attach_req {
	kaos_handle_t memory; /* +0  MAP_READ|MAP_WRITE */
	uint64_t first_page;  /* +8 */
	uint64_t page_count;  /* +16 1..512 */
	uint32_t direction;   /* +24 KAOS_ATTACH_* */
	uint32_t reserved;    /* +28 */
};
KAOS_ABI_SIZE(struct kaos_attach_req, 32);
KAOS_ABI_OFFSET(struct kaos_attach_req, memory, 0);
KAOS_ABI_OFFSET(struct kaos_attach_req, first_page, 8);
KAOS_ABI_OFFSET(struct kaos_attach_req, page_count, 16);
KAOS_ABI_OFFSET(struct kaos_attach_req, direction, 24);
KAOS_ABI_OFFSET(struct kaos_attach_req, reserved, 28);

struct kaos_platform_fb {
	uint64_t phys;        /* +0  0 = none */
	uint64_t size;        /* +8 */
	uint32_t width;       /* +16 */
	uint32_t height;      /* +20 */
	uint32_t stride;      /* +24 */
	uint32_t format;      /* +28 fourcc */
	uint64_t reserved[2]; /* +32 */
};
KAOS_ABI_SIZE(struct kaos_platform_fb, 48);
KAOS_ABI_OFFSET(struct kaos_platform_fb, phys, 0);
KAOS_ABI_OFFSET(struct kaos_platform_fb, size, 8);
KAOS_ABI_OFFSET(struct kaos_platform_fb, width, 16);
KAOS_ABI_OFFSET(struct kaos_platform_fb, height, 20);
KAOS_ABI_OFFSET(struct kaos_platform_fb, stride, 24);
KAOS_ABI_OFFSET(struct kaos_platform_fb, format, 28);
KAOS_ABI_OFFSET(struct kaos_platform_fb, reserved, 32);

/* The user-visible register vector of debug REGS_GET and REGS_SET. */
struct kaos_regs {
	uint64_t pc;    /* +0 */
	uint64_t x[31]; /* +8 x[i-1] holds x_i: x1 (ra) .. x31 (t6) */
};
KAOS_ABI_SIZE(struct kaos_regs, 256);
KAOS_ABI_OFFSET(struct kaos_regs, pc, 0);
KAOS_ABI_OFFSET(struct kaos_regs, x, 8);

#endif /* KAOS_ABI_STRUCTS_H */
