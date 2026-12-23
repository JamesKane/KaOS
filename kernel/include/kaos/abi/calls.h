/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * Call numbers, operation words, Trap functions and flags (LLD-02.1 §4.2-§4.5). A call number
 * goes in a7; for calls 33-39 and 41, a0 is the operation word. check-abi-doc compares the
 * call, op and function names here with LLD-02.1's tables.
 */
#ifndef KAOS_ABI_CALLS_H
#define KAOS_ABI_CALLS_H

/* §4.2. 42-64 are free; a number above 64, unassigned or retired is UNSUPPORTED. */
enum {
	KAOS_SYS_CAP_CLOSE = 1,
	KAOS_SYS_CAP_ATTENUATE = 2,
	KAOS_SYS_CAP_COPY = 3,
	KAOS_SYS_CAP_INFO = 4,
	KAOS_SYS_MEM_CREATE = 5,
	KAOS_SYS_VM_MAP = 6,
	KAOS_SYS_VM_UNMAP = 7,
	KAOS_SYS_VM_PROTECT = 8,
	KAOS_SYS_SCHED_CREATE = 9,
	KAOS_SYS_THREAD_CREATE = 10,
	KAOS_SYS_THREAD_START = 11,
	KAOS_SYS_THREAD_EXIT = 12,
	KAOS_SYS_THREAD_INFO = 13,
	KAOS_SYS_ADDR_WAIT = 14,
	KAOS_SYS_ADDR_WAKE = 15,
	KAOS_SYS_IPC_CALL = 16, /* short frame */
	KAOS_SYS_IPC_RECV = 17, /* short frame */
	KAOS_SYS_IPC_REPLY = 18,
	KAOS_SYS_IPC_REPLY_RECV = 19, /* short frame */
	KAOS_SYS_ENDPOINT_CREATE = 20,
	KAOS_SYS_BADGE_MINT = 21,
	KAOS_SYS_SIGNAL_CREATE = 22,
	KAOS_SYS_SIGNAL_RAISE = 23,
	KAOS_SYS_SIGNAL_WAIT = 24,
	KAOS_SYS_WAITSET_CREATE = 25,
	KAOS_SYS_WAITSET_WATCH = 26,
	KAOS_SYS_WAITSET_WAIT = 27,
	KAOS_SYS_DOMAIN_CREATE = 28,
	KAOS_SYS_DOMAIN_KILL = 29,
	KAOS_SYS_FAULT_BIND = 30,
	KAOS_SYS_DOMAIN_INFO = 31,
	KAOS_SYS_LOG_WRITE = 32,
	KAOS_SYS_LEASE = 33,
	KAOS_SYS_MEM = 34,
	KAOS_SYS_DEBUG = 35,
	KAOS_SYS_SCHED = 36,
	KAOS_SYS_DOORBELL = 37,
	KAOS_SYS_SUPPLY = 38,       /* P2 */
	KAOS_SYS_SIGNAL_CTL = 39,   /* P2 */
	KAOS_SYS_BADGE_REVOKE = 40, /* P2 */
	KAOS_SYS_THREAD_CTL = 41,
};

/* cap_close a1: end the object too; the handle needs DESTROY. */
enum {
	KAOS_CAP_CLOSE_DESTROY = 1 << 0,
};

/* §4.3 mem_create flags (a1); cap_info aux1 of a Memory reports them, with SEALED. With CONTIGUOUS
 * a2 is the run's alignment, as log2 of pages. With WITHIN_REACH a3 is the Stream whose device is
 * to reach every frame; with CONTIGUOUS alone a3 may be one, or 0. */
enum {
	KAOS_MEM_EAGER = 1 << 0,
	KAOS_MEM_EXEC = 1 << 1,
	KAOS_MEM_RESIZABLE = 1 << 2,
	KAOS_MEM_PAGED = 1 << 3,
	KAOS_MEM_CONTIGUOUS = 1 << 4,
	KAOS_MEM_SEALED = 1 << 5, /* reported only; INVALID at creation */
	KAOS_MEM_WITHIN_REACH = 1 << 6,
	KAOS_MEM_ATTR_SHIFT = 7, /* bits 7-8 */
	KAOS_MEM_ATTR_MASK = 3 << 7,
	KAOS_MEM_ATTR_CACHED = 0 << 7,
	KAOS_MEM_ATTR_WRITE_COMBINE = 1 << 7,
	KAOS_MEM_ATTR_UNCACHED = 2 << 7,
};

/* §4.3 vm_map a5 and vm_protect a3. */
enum {
	KAOS_PROT_READ = 1 << 0,
	KAOS_PROT_WRITE = 1 << 1,
	KAOS_PROT_EXEC = 1 << 2,  /* never with WRITE */
	KAOS_MAP_FIXED = 1 << 16, /* vm_map only */
};

/* signal_create a0; sched_create a0 and kaos_sched_config.kind. */
enum {
	KAOS_SIGNAL_TIMELINE = 1 << 0, /* P2 */
	KAOS_SCHED_FIXED = 0,
	KAOS_SCHED_TIMESHARE = 1,
	KAOS_SCHED_DEADLINE = 2, /* P2 */
	KAOS_SCHED_HINT_BALANCED = 0,
	KAOS_SCHED_HINT_PERFORMANCE = 1, /* P4 */
	KAOS_SCHED_HINT_EFFICIENCY = 2,  /* P4 */
};

/* §4.4 wait-set source bits. */
enum {
	KAOS_WS_REACHED = 1 << 0,   /* timeline Signal (P2) */
	KAOS_WS_READABLE = 1 << 0,  /* Endpoint */
	KAOS_WS_ENDED = 1 << 0,     /* Domain */
	KAOS_WS_FIRED = 1 << 0,     /* Line */
	KAOS_WS_PEER_GONE = 1 << 0, /* Doorbell manager */
	KAOS_WS_STOPPED = 1 << 0,   /* Thread (P2) */
	KAOS_WS_EXITED = 1 << 1,    /* Thread (P2) */
	KAOS_WS_QUIESCING = 1 << 0, /* Lease (P2) */
	KAOS_WS_CLEAR = 1 << 1,     /* Lease, Supply (P2) */
	KAOS_WS_ENDING = 1 << 0,    /* Supply (P2) */
	KAOS_WS_PINNED = 1 << 2,    /* Supply (P2) */
};

/* §4.5 lease (33). */
enum {
	KAOS_LEASE_OP_ROOT = 0,
	KAOS_LEASE_OP_WINDOW = 1,
	KAOS_LEASE_OP_LINE = 2,
	KAOS_LEASE_OP_ACK = 3,
	KAOS_LEASE_OP_INFO = 4,
	KAOS_LEASE_OP_STREAM = 5,
	KAOS_LEASE_OP_ATTACH = 6,
	KAOS_LEASE_OP_DETACH = 7,
	KAOS_LEASE_OP_PLATFORM = 8,
	KAOS_LEASE_OP_END = 9,
	KAOS_LEASE_OP_DONE = 10,
	KAOS_LEASE_OP_STATE = 11,
	KAOS_LEASE_OP_TRAP = 12,
	KAOS_LEASE_OP_TRAP_CALL = 13,
	KAOS_LEASE_OP_DESTROY_DERIVED = 14,
	KAOS_LEASE_OP_STREAM_SYNC = 15,
	KAOS_LEASE_OP_MSI = 16,           /* P2, AIA only */
	KAOS_LEASE_OP_DIVIDE = 17,        /* P2 */
	KAOS_LEASE_OP_PART_OFFER = 18,    /* P2 */
	KAOS_LEASE_OP_PART_CLAIM = 19,    /* P2 */
	KAOS_LEASE_OP_LINE_MASK = 20,     /* P2 */
	KAOS_LEASE_OP_LINE_MODERATE = 21, /* P2 */
	KAOS_LEASE_OP_UNCONFINED = 22,    /* P2 */
	KAOS_LEASE_OP_SLICE = 23,         /* P3+ */
	KAOS_LEASE_OP_STOP_BEGIN = 24,    /* P2 */
	KAOS_LEASE_OP_STOP_PROVED = 25,   /* P2 */

	KAOS_LEASE_WINDOW_WC = 1 << 0, /* WINDOW a4 (P2) */
	KAOS_LEASE_END_GONE = 1 << 0,  /* END a2 */
	KAOS_LEASE_HELD = 0,           /* STATE a1 */
	KAOS_LEASE_QUIESCING = 1,
	KAOS_LEASE_CLEAR = 2,
	KAOS_SYNC_TO_DEVICE = 1,                    /* STREAM_SYNC a5: clean */
	KAOS_SYNC_BEFORE_DEVICE_WRITE = 2,          /* flush */
	KAOS_SYNC_AFTER_DEVICE_WRITE = 3,           /* flush, never cbo.inval */
	KAOS_STREAM_SYNC_MAX = 2 << 20,             /* bytes per STREAM_SYNC */
	KAOS_LEASE_DIVIDE_PASS_DMA_DIRECT = 1 << 0, /* DIVIDE, PART_OFFER a3/a5 */
	KAOS_LEASE_DIVIDE_PASS_DIVIDE = 1 << 1,
	KAOS_PART_OFFER_MAX_SUPPLIES = 4,
	KAOS_STREAM_AUX1_COHERENT = 1 << 0, /* cap_info aux1 of a Stream */
	KAOS_STREAM_AUX1_DIRECT = 1 << 1,
};

/* MSI a2: the caller's core. */
#define KAOS_LEASE_MSI_THIS_CORE 0xFFFFFFFFFFFFFFFFull

/* §4.5 Trap functions (lease TRAP_CALL a2). */
enum {
	KAOS_TRAP_FN_PROBE = 0,
	KAOS_TRAP_FN_SYSTEM_RESET = 1,
	KAOS_TRAP_FN_SYSTEM_OFF = 2,
	KAOS_TRAP_FN_WARM_BOOT = 3,
	KAOS_TRAP_FN_TRACE = 4,
	KAOS_TRAP_FN_CLOCK_SET = 5,
	KAOS_TRAP_FN_FW_REG = 6, /* reserved until Q-01.2 */
	KAOS_RESET_COLD = 0,
	KAOS_RESET_WARM = 1,
};

/* §4.5 mem (34). */
enum {
	KAOS_MEM_OP_RESIZE = 0,
	KAOS_MEM_OP_SUPPLY = 1,
	KAOS_MEM_OP_SCAN = 2,    /* P2 */
	KAOS_MEM_OP_DISCARD = 3, /* P2 */
	KAOS_MEM_OP_SEAL = 4,
	KAOS_MEM_OP_CLONE_COW = 5, /* P2 */
	KAOS_MEM_OP_SYNC_ICACHE = 6,
	KAOS_MEM_OP_SLICE = 7,

	KAOS_MEM_SCAN_ACCESSED = 1 << 0, /* SCAN a4 */
	KAOS_MEM_SCAN_DIRTY = 1 << 1,
	KAOS_MEM_SCAN_CLEAR = 1 << 8,
	KAOS_MEM_SCAN_MAX = 4096,
};

/* SUPPLY a5 bit 63: take the source's frames (P2). */
#define KAOS_MEM_SUPPLY_MOVE 0x8000000000000000ull

/* §4.5 debug (35). */
enum {
	KAOS_DEBUG_OP_THREADS = 0,
	KAOS_DEBUG_OP_OPEN = 1,
	KAOS_DEBUG_OP_STOP = 2,
	KAOS_DEBUG_OP_RESUME = 3,
	KAOS_DEBUG_OP_REGS_GET = 4,
	KAOS_DEBUG_OP_REGS_SET = 5,
	KAOS_DEBUG_OP_MEM_READ = 6,
	KAOS_DEBUG_OP_MEM_WRITE = 7,
	KAOS_DEBUG_OP_INTERPOSE = 8, /* P2 */

	KAOS_DEBUG_FRAME_SHORT = 1 << 1, /* REGS_GET a3 */
	KAOS_DEBUG_FRAME_REWOUND = 1 << 2,
};

/* §4.5 sched (36). */
enum {
	KAOS_SCHED_OP_CONFIGURE = 0,
	KAOS_SCHED_OP_INFO = 1,
	KAOS_SCHED_OP_BIND = 2,
	KAOS_SCHED_OP_YIELD = 3,
	KAOS_SCHED_OP_CORE_INFO = 4, /* reserved, P4 */
};

/* §4.5 doorbell (37). */
enum {
	KAOS_DOORBELL_OP_CREATE = 0,
	KAOS_DOORBELL_OP_RING = 1,
};

/* §4.5 supply (38), P2. */
enum {
	KAOS_SUPPLY_OP_CREATE = 0,
	KAOS_SUPPLY_OP_BIND = 1,
	KAOS_SUPPLY_OP_END = 2,
	KAOS_SUPPLY_OP_DONE = 3,
	KAOS_SUPPLY_MAX_PARENTS = 4,
	KAOS_SUPPLY_END_BEGUN = 0, /* END a1 */
	KAOS_SUPPLY_END_CLEAR = 1,
	KAOS_SUPPLY_END_PINNED = 2,
};

/* §4.5 signal_ctl (39), P2. */
enum {
	KAOS_SIGNAL_OP_ADVANCE = 0,
	KAOS_SIGNAL_OP_POISON = 1,
};

/* §4.5 thread_ctl (41). */
enum {
	KAOS_THREAD_OP_SET_NAME = 0,
	KAOS_THREAD_OP_KILL = 1,
};

#endif /* KAOS_ABI_CALLS_H */
