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
#define CORE_LOADED 104
#define CORE_SCHED 128
#define CORE_INTC 1920
#define CORE_TLB 1984
#define CORE_REQ 2048
#define CORE_CLOCK 2624
#define CORE_KOIDS 2688
#define CORE_DEBUG 2752
#define CORE_RESERVED 3136
#define CORE_SIZE 4096

// The secondary start block (LLD-01.1 §3.5).
#define START_SATP_TRAMPOLINE 0
#define START_SATP_KERNEL 8
#define START_STACK_TOP 16
#define START_CORE 24
#define START_ENTRY 32
#define START_KERNEL_OFFSET 40
#define START_STATUS 48
#define START_CLAIM 56
#define START_DETAIL 60
#define START_SIZE 64
#define START_ARRIVED 1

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
	std::uint64_t cur_frame;     // LLD-01.2
	std::uint64_t kstack_top;    // VA
	std::uint64_t kstack_limit;  // lowest usable address, above the guard
	std::uint64_t scratch;       // trap entry's spill word, LLD-01.2
	std::uint64_t emergency_top; // VA, top of the emergency stack
	std::uint64_t fp_owner;      // LLD-01.2 §4.9
	std::uint64_t fp_owner_serial;
	std::uint64_t vec_owner;
	std::uint64_t vec_owner_serial;
	std::uint64_t self;  // VA of this record
	std::uint64_t index; // dense core number
	std::uint64_t hartid;
	std::uint64_t current; // thread record VA, or 0 (LLD-02.5)
	std::uint64_t loaded;  // the thread whose FP and vector registers are on this core, or 0
	std::uint8_t head_pad_[CORE_SCHED - 112];
	std::uint8_t sched_[CORE_INTC - CORE_SCHED];     // LLD-02.5 §3.5
	std::uint8_t intc_[CORE_TLB - CORE_INTC];        // CoreIntc, LLD-01.4 §3.2
	std::uint8_t tlb_[CORE_REQ - CORE_TLB];          // CoreTlb, LLD-01.5 §3.2
	std::uint8_t req_[CORE_CLOCK - CORE_REQ];        // ShootReq, LLD-01.5 §3.3
	std::uint8_t clock_[CORE_KOIDS - CORE_CLOCK];    // CoreClock, LLD-01.2 §4.14
	std::uint8_t koids_[CORE_DEBUG - CORE_KOIDS];    // KoidBlock, LLD-02.3 §4.14
	std::uint8_t debug_[CORE_RESERVED - CORE_DEBUG]; // DebugCore, LLD-02.3 §4.16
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
static_assert(offsetof(Core, loaded) == CORE_LOADED);
static_assert(offsetof(Core, sched_) == CORE_SCHED);
static_assert(offsetof(Core, intc_) == CORE_INTC);
static_assert(offsetof(Core, tlb_) == CORE_TLB);
static_assert(offsetof(Core, req_) == CORE_REQ);
static_assert(offsetof(Core, clock_) == CORE_CLOCK);
static_assert(offsetof(Core, koids_) == CORE_KOIDS);
static_assert(offsetof(Core, debug_) == CORE_DEBUG);
static_assert(offsetof(Core, reserved_) == CORE_RESERVED);
static_assert(sizeof(Core) == CORE_SIZE);

// One per core in .bss; its physical address is the HSM opaque argument (LLD-01.1 §3.5).
struct alignas(64) SecondaryStart {
	std::uint64_t satp_trampoline;
	std::uint64_t satp_kernel;
	std::uint64_t stack_top;     // VA
	std::uint64_t core;          // VA of the Core record
	std::uint64_t entry;         // VA of secondary_main
	std::uint64_t kernel_offset; // KERNEL_LINK_BASE - load_pa
	std::uint64_t status;        // StartStatus, written by the secondary
	std::uint32_t claim;         // StartClaim: the first exchange decides who gave up on whom
	std::uint32_t detail;        // with status Mismatch: the Mismatch bits (harts.hpp)
};

static_assert(offsetof(SecondaryStart, satp_trampoline) == START_SATP_TRAMPOLINE);
static_assert(offsetof(SecondaryStart, satp_kernel) == START_SATP_KERNEL);
static_assert(offsetof(SecondaryStart, stack_top) == START_STACK_TOP);
static_assert(offsetof(SecondaryStart, core) == START_CORE);
static_assert(offsetof(SecondaryStart, entry) == START_ENTRY);
static_assert(offsetof(SecondaryStart, kernel_offset) == START_KERNEL_OFFSET);
static_assert(offsetof(SecondaryStart, status) == START_STATUS);
static_assert(offsetof(SecondaryStart, claim) == START_CLAIM);
static_assert(offsetof(SecondaryStart, detail) == START_DETAIL);
static_assert(sizeof(SecondaryStart) == START_SIZE);

// What early_map hands the entry assembly (LLD-01.1 §4.2). In .bss.
struct EarlyResult {
	std::uint64_t satp;   // Sv39 | root PPN, ASID 0
	std::uint64_t offset; // KERNEL_LINK_BASE - load_pa
	std::uint64_t ident0; // root indices of the identity gigapages (EARLY_IDENT_NONE = none)
	std::uint64_t ident1;
	std::uint64_t dtb_va; // the devicetree in the early window
};

static_assert(offsetof(EarlyResult, satp) == EARLY_SATP);
static_assert(offsetof(EarlyResult, offset) == EARLY_OFFSET);
static_assert(offsetof(EarlyResult, ident0) == EARLY_IDENT0);
static_assert(offsetof(EarlyResult, ident1) == EARLY_IDENT1);
static_assert(offsetof(EarlyResult, dtb_va) == EARLY_DTB_VA);
static_assert(sizeof(EarlyResult) == EARLY_SIZE);

} // namespace kaos::crucible

#endif // __ASSEMBLER__
