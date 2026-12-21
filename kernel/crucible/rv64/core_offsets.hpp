// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The head of the per-core `Core` record (LLD-01.1 §3.4) and the early result of early_map
// (§4.2): the offsets assembly uses, written once here. Assembly includes this file and sees
// only the macros; C++ also gets the structs, with every offset asserted against the macros.
//
// The record is 4 KiB. This file fixes the words the entry and trap code use; the rest is
// reserved space each owner replaces with its own type: the scheduler (LLD-02.5 §3.5, offsets
// 128-1919), the interrupt controller (LLD-01.4 §3.2), the TLB (LLD-01.5 §3.2, §3.3).
#pragma once

#define CORE_CUR_FRAME 0
#define CORE_KSTACK_TOP 8
#define CORE_KSTACK_LIMIT 16
#define CORE_SCRATCH 24
#define CORE_EMERGENCY_TOP 32
#define CORE_FP_OWNER 40
#define CORE_FP_OWNER_SERIAL 48
#define CORE_VEC_OWNER 56
#define CORE_VEC_OWNER_SERIAL 64
#define CORE_SELF 72
#define CORE_INDEX 80
#define CORE_HARTID 88
#define CORE_CURRENT 96
#define CORE_SCHED 128
#define CORE_INTC 1920
#define CORE_TLB 1984
#define CORE_REQ 2048
#define CORE_RESERVED 2624
#define CORE_SIZE 4096

#define EARLY_SATP 0
#define EARLY_OFFSET 8
#define EARLY_IDENT0 16
#define EARLY_IDENT1 24
#define EARLY_DTB_VA 32
#define EARLY_SIZE 40

// Error codes early_map returns and fail_code prints as `KAOS E<n>` (LLD-01.1 §6).
#define EARLY_E1_MISALIGNED 1
#define EARLY_E2_IMAGE_SIZE 2
#define EARLY_E3_DEVICETREE 3
#define EARLY_E4_IMAGE_HIGH 4
#define EARLY_E5_NO_SV39 5
#define EARLY_IDENT_NONE 512

#ifndef __ASSEMBLER__

#include <cstddef>
#include <cstdint>

namespace kaos::crucible {

struct alignas(64) Core {
    std::uint64_t cur_frame;            // LLD-01.2
    std::uint64_t kstack_top;           // VA
    std::uint64_t kstack_limit;         // lowest usable address, above the guard
    std::uint64_t scratch;              // trap entry's spill word, LLD-01.2
    std::uint64_t emergency_top;        // VA, top of the emergency stack
    std::uint64_t fp_owner;             // LLD-01.2 §4.9
    std::uint64_t fp_owner_serial;
    std::uint64_t vec_owner;
    std::uint64_t vec_owner_serial;
    std::uint64_t self;                 // VA of this record
    std::uint64_t index;                // dense core number
    std::uint64_t hartid;
    std::uint64_t current;              // thread record VA, or 0 (LLD-02.5)
    std::uint8_t head_pad_[CORE_SCHED - 104];
    std::uint8_t sched_[CORE_INTC - CORE_SCHED];        // LLD-02.5 §3.5
    std::uint8_t intc_[CORE_TLB - CORE_INTC];           // CoreIntc, LLD-01.4 §3.2
    std::uint8_t tlb_[CORE_REQ - CORE_TLB];             // CoreTlb, LLD-01.5 §3.2
    std::uint8_t req_[CORE_RESERVED - CORE_REQ];        // ShootReq, LLD-01.5 §3.3
    std::uint8_t reserved_[CORE_SIZE - CORE_RESERVED];
};

static_assert(offsetof(Core, cur_frame) == CORE_CUR_FRAME);
static_assert(offsetof(Core, kstack_top) == CORE_KSTACK_TOP);
static_assert(offsetof(Core, kstack_limit) == CORE_KSTACK_LIMIT);
static_assert(offsetof(Core, scratch) == CORE_SCRATCH);
static_assert(offsetof(Core, emergency_top) == CORE_EMERGENCY_TOP);
static_assert(offsetof(Core, fp_owner) == CORE_FP_OWNER);
static_assert(offsetof(Core, fp_owner_serial) == CORE_FP_OWNER_SERIAL);
static_assert(offsetof(Core, vec_owner) == CORE_VEC_OWNER);
static_assert(offsetof(Core, vec_owner_serial) == CORE_VEC_OWNER_SERIAL);
static_assert(offsetof(Core, self) == CORE_SELF);
static_assert(offsetof(Core, index) == CORE_INDEX);
static_assert(offsetof(Core, hartid) == CORE_HARTID);
static_assert(offsetof(Core, current) == CORE_CURRENT);
static_assert(offsetof(Core, sched_) == CORE_SCHED);
static_assert(offsetof(Core, intc_) == CORE_INTC);
static_assert(offsetof(Core, tlb_) == CORE_TLB);
static_assert(offsetof(Core, req_) == CORE_REQ);
static_assert(offsetof(Core, reserved_) == CORE_RESERVED);
static_assert(sizeof(Core) == CORE_SIZE);

// What early_map hands the entry assembly (LLD-01.1 §4.2). In .bss.
struct EarlyResult {
    std::uint64_t satp;      // Sv39 | root PPN, ASID 0
    std::uint64_t offset;    // KERNEL_LINK_BASE - load_pa
    std::uint64_t ident0;    // root indices of the identity gigapages (EARLY_IDENT_NONE = none)
    std::uint64_t ident1;
    std::uint64_t dtb_va;    // the devicetree in the early window
};

static_assert(offsetof(EarlyResult, satp) == EARLY_SATP);
static_assert(offsetof(EarlyResult, offset) == EARLY_OFFSET);
static_assert(offsetof(EarlyResult, ident0) == EARLY_IDENT0);
static_assert(offsetof(EarlyResult, ident1) == EARLY_IDENT1);
static_assert(offsetof(EarlyResult, dtb_va) == EARLY_DTB_VA);
static_assert(sizeof(EarlyResult) == EARLY_SIZE);

}  // namespace kaos::crucible

#endif  // __ASSEMBLER__
