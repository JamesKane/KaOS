/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * The user support page (LLD-02.1 §4.9): one read-only page, the same frame in every domain, at
 * the second-last page of the user window. Programs take its address from a1 at start (or
 * kaos_start_info), never from a constant. Boot words are written once before the first
 * program; the rest follow the sequence protocol, read with the readers below.
 */
#ifndef KAOS_ABI_SUPPORT_H
#define KAOS_ABI_SUPPORT_H

#include "types.h"

enum {
	KAOS_SUPPORT_MAGIC = 0x5055534B, /* "KSUP" */
	KAOS_USER_VA_MIN = 0x10000,
	KAOS_TICKS_TO_NS_SHIFT = 32,

	/* user_cbo */
	KAOS_USER_CBO_CLEAN = 1 << 0,
	KAOS_USER_CBO_FLUSH = 1 << 1,
	KAOS_USER_CBO_ZERO = 1 << 2,
	KAOS_USER_CBO_INVAL = 1 << 3, /* always 0 in KaOS */

	/* dma_fence */
	KAOS_DMA_FENCE_COHERENT = 0,  /* fence w,o */
	KAOS_DMA_FENCE_CBO_CLEAN = 1, /* cbo.clean the descriptor's blocks, fence iorw,iorw */
	KAOS_DMA_FENCE_SYSCALL = 2,   /* lease STREAM_SYNC, then fence w,o */

	/* KAOS_ISA_*: user-visible extensions on every started core (isa_common, core classes). */
	KAOS_ISA_RV64GC = 1 << 0,
	KAOS_ISA_ZBA = 1 << 1,
	KAOS_ISA_ZBB = 1 << 2,
	KAOS_ISA_ZBS = 1 << 3,
	KAOS_ISA_V = 1 << 4,
	KAOS_ISA_ZICBOM = 1 << 5,
	KAOS_ISA_ZICBOZ = 1 << 6,
	KAOS_ISA_ZICBOP = 1 << 7,
	KAOS_ISA_ZICOND = 1 << 8,
	KAOS_ISA_ZIHINTPAUSE = 1 << 9,
	KAOS_ISA_ZAWRS = 1 << 10,
	KAOS_ISA_ZFH = 1 << 11,
	KAOS_ISA_ZVFH = 1 << 12,
	KAOS_ISA_ZVBB = 1 << 13,
	KAOS_ISA_ZKT = 1 << 14,
	KAOS_ISA_ZFA = 1 << 15,
	KAOS_ISA_ZACAS = 1 << 16,
	KAOS_ISA_ZALASR = 1 << 17,
	KAOS_ISA_ZKR = 1 << 18,
	KAOS_ISA_ZBC = 1 << 19,
	KAOS_ISA_ZVKT = 1 << 20,

	/* KAOS_PLAT_*: platform_flags. */
	KAOS_PLAT_SV48 = 1 << 0,
	KAOS_PLAT_SVPBMT = 1 << 1,
	KAOS_PLAT_SVINVAL = 1 << 2,
	KAOS_PLAT_SVADU = 1 << 3,
	KAOS_PLAT_SSTC = 1 << 4,
	KAOS_PLAT_AIA = 1 << 5,
	KAOS_PLAT_IOMMU = 1 << 6,
	KAOS_PLAT_DMA_COHERENT = 1 << 7,
	KAOS_PLAT_USER_RDTIME = 1 << 8,
	KAOS_PLAT_FW_REGISTERS = 1 << 9,
};

#define KAOS_SUPPORT_VA_SV39 0x0000003FFFFFE000ull
#define KAOS_SUPPORT_VA_SV48 0x00007FFFFFFFE000ull

struct kaos_core_class {
	uint64_t isa;             /* +0  KAOS_ISA_* */
	uint32_t vlenb;           /* +8 */
	uint16_t capacity;        /* +12 1024 = fastest */
	uint16_t efficiency;      /* +14 */
	uint16_t node;            /* +16 */
	uint16_t cache_group;     /* +18 */
	uint32_t cbom_block_size; /* +20 */
	uint8_t id;               /* +24 */
	uint8_t reserved[7];      /* +25 */
};
KAOS_ABI_SIZE(struct kaos_core_class, 32);
KAOS_ABI_OFFSET(struct kaos_core_class, isa, 0);
KAOS_ABI_OFFSET(struct kaos_core_class, vlenb, 8);
KAOS_ABI_OFFSET(struct kaos_core_class, capacity, 12);
KAOS_ABI_OFFSET(struct kaos_core_class, efficiency, 14);
KAOS_ABI_OFFSET(struct kaos_core_class, node, 16);
KAOS_ABI_OFFSET(struct kaos_core_class, cache_group, 18);
KAOS_ABI_OFFSET(struct kaos_core_class, cbom_block_size, 20);
KAOS_ABI_OFFSET(struct kaos_core_class, id, 24);
KAOS_ABI_OFFSET(struct kaos_core_class, reserved, 25);

/* K.60: each core writes only its own entry, at each switch to a thread and going idle. */
struct kaos_core_load {
	uint64_t seq;      /* +0  odd while the core writes */
	uint64_t busy_ns;  /* +8  busy time up to since_ns; never decreases */
	uint64_t since_ns; /* +16 */
	uint64_t running;  /* +24 1 if a thread was on the core at since_ns */
};
KAOS_ABI_SIZE(struct kaos_core_load, 32);
KAOS_ABI_OFFSET(struct kaos_core_load, seq, 0);
KAOS_ABI_OFFSET(struct kaos_core_load, busy_ns, 8);
KAOS_ABI_OFFSET(struct kaos_core_load, since_ns, 16);
KAOS_ABI_OFFSET(struct kaos_core_load, running, 24);

struct kaos_support_page {
	/* Written once at boot. */
	uint32_t magic;             /* 0x000 KAOS_SUPPORT_MAGIC */
	uint32_t abi_version;       /* 0x004 */
	uint32_t page_size;         /* 0x008 4096 */
	uint32_t paging_mode;       /* 0x00C 39 or 48 */
	uint64_t user_va_min;       /* 0x010 KAOS_USER_VA_MIN */
	uint64_t user_va_end;       /* 0x018 exclusive; this page is below it */
	uint64_t support_page_va;   /* 0x020 */
	uint64_t timebase_hz;       /* 0x028 rate of rdtime */
	uint64_t ticks_to_ns_mult;  /* 0x030 */
	uint32_t ticks_to_ns_shift; /* 0x038 */
	uint32_t cores_online;      /* 0x03C */
	uint64_t isa_common;        /* 0x040 KAOS_ISA_* on every started core */
	uint64_t platform_flags;    /* 0x048 KAOS_PLAT_* */
	uint32_t cbom_block_size;   /* 0x050 0 = no Zicbom */
	uint32_t cboz_block_size;   /* 0x054 0 = no Zicboz */
	uint32_t user_cbo;          /* 0x058 KAOS_USER_CBO_* */
	uint32_t dma_fence;         /* 0x05C KAOS_DMA_FENCE_* */
	uint32_t vlenb_min;         /* 0x060 bytes; 0 = no V on some core */
	uint32_t core_class_count;  /* 0x064 1 until P4 */
	uint32_t entropy_credited;  /* 0x068 */
	uint32_t reserved0;         /* 0x06C */
	uint8_t reserved1[16];      /* 0x070 */
	uint32_t core_to_hart[64];  /* 0x080 */
	uint8_t reserved2[128];     /* 0x180 */
	/* Sequence protocol. utc_* is written by Trap CLOCK_SET; all zero: UTC unknown. */
	uint64_t utc_seq;                     /* 0x200 */
	uint64_t utc_seconds;                 /* 0x208 */
	uint64_t utc_nanoseconds;             /* 0x210 */
	uint64_t utc_ticks_at;                /* 0x218 rdtime at that instant */
	uint64_t mem_seq;                     /* 0x220 core 0, at most every 250 ms */
	uint64_t frames_total;                /* 0x228 */
	uint64_t frames_free;                 /* 0x230 */
	uint64_t frames_counted_ns;           /* 0x238 */
	uint8_t reserved3[192];               /* 0x240 */
	struct kaos_core_class core_class[8]; /* 0x300 class 0 filled at boot (P4 for more) */
	struct kaos_core_load core_load[64];  /* 0x400 per core; cores past 64 unreported */
	uint8_t reserved4[1024]; /* 0xC00; a debug kernel counts here (LLD-02.2 §8.3): not ABI */
};
KAOS_ABI_SIZE(struct kaos_support_page, 4096);
KAOS_ABI_OFFSET(struct kaos_support_page, magic, 0x000);
KAOS_ABI_OFFSET(struct kaos_support_page, abi_version, 0x004);
KAOS_ABI_OFFSET(struct kaos_support_page, page_size, 0x008);
KAOS_ABI_OFFSET(struct kaos_support_page, paging_mode, 0x00C);
KAOS_ABI_OFFSET(struct kaos_support_page, user_va_min, 0x010);
KAOS_ABI_OFFSET(struct kaos_support_page, user_va_end, 0x018);
KAOS_ABI_OFFSET(struct kaos_support_page, support_page_va, 0x020);
KAOS_ABI_OFFSET(struct kaos_support_page, timebase_hz, 0x028);
KAOS_ABI_OFFSET(struct kaos_support_page, ticks_to_ns_mult, 0x030);
KAOS_ABI_OFFSET(struct kaos_support_page, ticks_to_ns_shift, 0x038);
KAOS_ABI_OFFSET(struct kaos_support_page, cores_online, 0x03C);
KAOS_ABI_OFFSET(struct kaos_support_page, isa_common, 0x040);
KAOS_ABI_OFFSET(struct kaos_support_page, platform_flags, 0x048);
KAOS_ABI_OFFSET(struct kaos_support_page, cbom_block_size, 0x050);
KAOS_ABI_OFFSET(struct kaos_support_page, cboz_block_size, 0x054);
KAOS_ABI_OFFSET(struct kaos_support_page, user_cbo, 0x058);
KAOS_ABI_OFFSET(struct kaos_support_page, dma_fence, 0x05C);
KAOS_ABI_OFFSET(struct kaos_support_page, vlenb_min, 0x060);
KAOS_ABI_OFFSET(struct kaos_support_page, core_class_count, 0x064);
KAOS_ABI_OFFSET(struct kaos_support_page, entropy_credited, 0x068);
KAOS_ABI_OFFSET(struct kaos_support_page, reserved0, 0x06C);
KAOS_ABI_OFFSET(struct kaos_support_page, reserved1, 0x070);
KAOS_ABI_OFFSET(struct kaos_support_page, core_to_hart, 0x080);
KAOS_ABI_OFFSET(struct kaos_support_page, reserved2, 0x180);
KAOS_ABI_OFFSET(struct kaos_support_page, utc_seq, 0x200);
KAOS_ABI_OFFSET(struct kaos_support_page, utc_seconds, 0x208);
KAOS_ABI_OFFSET(struct kaos_support_page, utc_nanoseconds, 0x210);
KAOS_ABI_OFFSET(struct kaos_support_page, utc_ticks_at, 0x218);
KAOS_ABI_OFFSET(struct kaos_support_page, mem_seq, 0x220);
KAOS_ABI_OFFSET(struct kaos_support_page, frames_total, 0x228);
KAOS_ABI_OFFSET(struct kaos_support_page, frames_free, 0x230);
KAOS_ABI_OFFSET(struct kaos_support_page, frames_counted_ns, 0x238);
KAOS_ABI_OFFSET(struct kaos_support_page, reserved3, 0x240);
KAOS_ABI_OFFSET(struct kaos_support_page, core_class, 0x300);
KAOS_ABI_OFFSET(struct kaos_support_page, core_load, 0x400);
KAOS_ABI_OFFSET(struct kaos_support_page, reserved4, 0xC00);

/* ns = (ticks * mult) >> shift, with a 128-bit product. */
static inline uint64_t kaos_ticks_to_ns(const struct kaos_support_page* sp, uint64_t ticks)
{
	__extension__ typedef unsigned __int128 kaos_u128;
	return (uint64_t)(((kaos_u128)ticks * sp->ticks_to_ns_mult) >> sp->ticks_to_ns_shift);
}

/*
 * The sequence protocol's readers (§4.9): load seq with acquire (odd: the writer is inside,
 * pause and retry), copy the fields with relaxed loads, fence so the copies come before the
 * second load of seq, and retry if seq moved.
 */
#define KAOS_LOAD_RELAXED(p) __atomic_load_n((p), __ATOMIC_RELAXED)

static inline uint64_t kaos_seq_begin(const uint64_t* seq)
{
	for (;;) {
		uint64_t s = __atomic_load_n(seq, __ATOMIC_ACQUIRE);
		if ((s & 1) == 0) {
			return s;
		}
#if defined(__riscv)
		__asm__ volatile(".insn i 0x0F, 0, x0, x0, 0x010"); /* pause */
#endif
	}
}

static inline int kaos_seq_retry(const uint64_t* seq, uint64_t s)
{
	__atomic_thread_fence(__ATOMIC_ACQUIRE); /* fence r,rw: the copies before the reload */
	return __atomic_load_n(seq, __ATOMIC_RELAXED) != s;
}

struct kaos_utc {
	uint64_t seconds;
	uint64_t nanoseconds;
	uint64_t ticks_at;
};

struct kaos_mem_counts {
	uint64_t frames_total;
	uint64_t frames_free;
	uint64_t counted_ns;
};

struct kaos_load {
	uint64_t busy_ns;
	uint64_t since_ns;
	uint64_t running;
};

static inline struct kaos_utc kaos_support_utc(const struct kaos_support_page* sp)
{
	/* NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init): the loop sets every field */
	struct kaos_utc u;
	uint64_t s;
	do {
		s = kaos_seq_begin(&sp->utc_seq);
		u.seconds = KAOS_LOAD_RELAXED(&sp->utc_seconds);
		u.nanoseconds = KAOS_LOAD_RELAXED(&sp->utc_nanoseconds);
		u.ticks_at = KAOS_LOAD_RELAXED(&sp->utc_ticks_at);
	} while (kaos_seq_retry(&sp->utc_seq, s));
	return u;
}

static inline struct kaos_mem_counts kaos_support_mem(const struct kaos_support_page* sp)
{
	/* NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init): the loop sets every field */
	struct kaos_mem_counts m;
	uint64_t s;
	do {
		s = kaos_seq_begin(&sp->mem_seq);
		m.frames_total = KAOS_LOAD_RELAXED(&sp->frames_total);
		m.frames_free = KAOS_LOAD_RELAXED(&sp->frames_free);
		m.counted_ns = KAOS_LOAD_RELAXED(&sp->frames_counted_ns);
	} while (kaos_seq_retry(&sp->mem_seq, s));
	return m;
}

static inline struct kaos_load kaos_support_load(const struct kaos_support_page* sp, unsigned core)
{
	const struct kaos_core_load* c = &sp->core_load[core];
	/* NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init): the loop sets every field */
	struct kaos_load l;
	uint64_t s;
	do {
		s = kaos_seq_begin(&c->seq);
		l.busy_ns = KAOS_LOAD_RELAXED(&c->busy_ns);
		l.since_ns = KAOS_LOAD_RELAXED(&c->since_ns);
		l.running = KAOS_LOAD_RELAXED(&c->running);
	} while (kaos_seq_retry(&c->seq, s));
	return l;
}

#endif /* KAOS_ABI_SUPPORT_H */
