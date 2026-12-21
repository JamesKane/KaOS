/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * Hardware structures (LLD-02.1 §3.6, P2). The fields mean what LLD-02.6 §3.1-§3.2 says; the
 * layouts are fixed here.
 */
#ifndef KAOS_ABI_HW_H
#define KAOS_ABI_HW_H

#include "types.h"

enum {
	KAOS_DMA_COHERENT = 1 << 0, /* kaos_dma_id.flags */
	KAOS_DMA_OWN_MMU = 1 << 1,
	KAOS_LEASE_SPEC_PINNED = 1 << 0,      /* kaos_lease_spec.flags */
	KAOS_UNCONFINED_QUARANTINED = 1 << 0, /* kaos_unconfined.flags */
	KAOS_UNCONFINED_NONCOHERENT = 1 << 1,
	KAOS_UNCONFINED_OWN_MMU = 1 << 2,
};

struct kaos_range {
	uint64_t base;  /* +0 */
	uint64_t pages; /* +8 0: unused */
};
KAOS_ABI_SIZE(struct kaos_range, 16);
KAOS_ABI_OFFSET(struct kaos_range, base, 0);
KAOS_ABI_OFFSET(struct kaos_range, pages, 8);

struct kaos_reach_win {
	uint64_t phys_lo;    /* +0  first byte */
	uint64_t phys_hi;    /* +8  last byte, inclusive */
	uint64_t bus_offset; /* +16 device address = physical - bus_offset */
};
KAOS_ABI_SIZE(struct kaos_reach_win, 24);
KAOS_ABI_OFFSET(struct kaos_reach_win, phys_lo, 0);
KAOS_ABI_OFFSET(struct kaos_reach_win, phys_hi, 8);
KAOS_ABI_OFFSET(struct kaos_reach_win, bus_offset, 16);

struct kaos_dma_id {
	uint16_t unit;                /* +0  0: Direct; n >= 1: IOMMU unit n (P4) */
	uint16_t flags;               /* +2  KAOS_DMA_* */
	uint32_t first;               /* +4  first id */
	uint32_t count;               /* +8  0: unused */
	uint8_t nwin;                 /* +12 1..2 */
	uint8_t reserved[3];          /* +13 */
	struct kaos_reach_win win[2]; /* +16 */
};
KAOS_ABI_SIZE(struct kaos_dma_id, 64);
KAOS_ABI_OFFSET(struct kaos_dma_id, unit, 0);
KAOS_ABI_OFFSET(struct kaos_dma_id, flags, 2);
KAOS_ABI_OFFSET(struct kaos_dma_id, first, 4);
KAOS_ABI_OFFSET(struct kaos_dma_id, count, 8);
KAOS_ABI_OFFSET(struct kaos_dma_id, nwin, 12);
KAOS_ABI_OFFSET(struct kaos_dma_id, reserved, 13);
KAOS_ABI_OFFSET(struct kaos_dma_id, win, 16);

struct kaos_wire {
	uint32_t first; /* +0 */
	uint32_t count; /* +4 0: unused */
};
KAOS_ABI_SIZE(struct kaos_wire, 8);
KAOS_ABI_OFFSET(struct kaos_wire, first, 0);
KAOS_ABI_OFFSET(struct kaos_wire, count, 4);

struct kaos_lease_spec {
	struct kaos_range mmio[8]; /* +0 */
	struct kaos_dma_id dma[4]; /* +128 */
	struct kaos_wire wires[4]; /* +384 */
	uint16_t msi;              /* +416 */
	uint16_t contexts;         /* +418 */
	uint16_t bus_segment;      /* +420 */
	uint8_t bus_lo;            /* +422 lo > hi: no bus */
	uint8_t bus_hi;            /* +423 */
	uint32_t trap_mask;        /* +424 */
	uint32_t flags;            /* +428 KAOS_LEASE_SPEC_PINNED */
};
KAOS_ABI_SIZE(struct kaos_lease_spec, 432);
KAOS_ABI_OFFSET(struct kaos_lease_spec, mmio, 0);
KAOS_ABI_OFFSET(struct kaos_lease_spec, dma, 128);
KAOS_ABI_OFFSET(struct kaos_lease_spec, wires, 384);
KAOS_ABI_OFFSET(struct kaos_lease_spec, msi, 416);
KAOS_ABI_OFFSET(struct kaos_lease_spec, contexts, 418);
KAOS_ABI_OFFSET(struct kaos_lease_spec, bus_segment, 420);
KAOS_ABI_OFFSET(struct kaos_lease_spec, bus_lo, 422);
KAOS_ABI_OFFSET(struct kaos_lease_spec, bus_hi, 423);
KAOS_ABI_OFFSET(struct kaos_lease_spec, trap_mask, 424);
KAOS_ABI_OFFSET(struct kaos_lease_spec, flags, 428);

struct kaos_unconfined {
	uint64_t device_id;   /* +0 */
	uint64_t stream_koid; /* +8  0 for a quarantine record */
	uint64_t lease_koid;  /* +16 */
	uint64_t domain_koid; /* +24 */
	uint64_t pages;       /* +32 */
	uint32_t flags;       /* +40 KAOS_UNCONFINED_* */
	uint32_t reserved;    /* +44 */
};
KAOS_ABI_SIZE(struct kaos_unconfined, 48);
KAOS_ABI_OFFSET(struct kaos_unconfined, device_id, 0);
KAOS_ABI_OFFSET(struct kaos_unconfined, stream_koid, 8);
KAOS_ABI_OFFSET(struct kaos_unconfined, lease_koid, 16);
KAOS_ABI_OFFSET(struct kaos_unconfined, domain_koid, 24);
KAOS_ABI_OFFSET(struct kaos_unconfined, pages, 32);
KAOS_ABI_OFFSET(struct kaos_unconfined, flags, 40);
KAOS_ABI_OFFSET(struct kaos_unconfined, reserved, 44);

#endif /* KAOS_ABI_HW_H */
