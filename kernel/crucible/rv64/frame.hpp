// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The saved frame, the thread's context record and the CSR bits the trap path uses (LLD-01.2
// §2, §3). Assembly includes this file and sees only the macros; C++ also gets the structs,
// with every offset asserted against the macros. Built for the host too (trap_test).
#pragma once

// ---- §2.1 CSR bits --------------------------------------------------------------------------
#define SSTATUS_SIE (1 << 1)
#define SSTATUS_SPIE (1 << 5)
#define SSTATUS_SPP (1 << 8)
#define SSTATUS_VS_SHIFT 9
#define SSTATUS_VS_MASK (3 << 9)
#define SSTATUS_VS_INITIAL (1 << 9)
#define SSTATUS_FS_SHIFT 13
#define SSTATUS_FS_MASK (3 << 13)
#define SSTATUS_FS_CLEAN (2 << 13)
#define SSTATUS_SUM (1 << 18)
#define SSTATUS_MXR (1 << 19)
#define SCAUSE_ECALL_U 8

// ---- §2.3, §3.1 the frame ---------------------------------------------------------------------
#define FRAME_SIZE 288
#define KFRAME_SIZE 288
#define F_X(n) (8 * ((n) - 1))
#define F_PC 248
#define F_SSTATUS 256
#define F_STVAL 264
#define F_SCAUSE 272
#define F_FLAGS 280
#define FLAG_SYSCALL 1
#define FLAG_SHORT 2
#define FLAG_REWOUND 4
#define ECALL_LEN 4

// §3.3 the context record's FP and vector parts.
#define CTX_FP 288
#define CTX_VCSR 552
#define CTX_VEC_INLINE 1024
#define CONTEXT_SIZE 2048

#ifndef __ASSEMBLER__

#include <cstddef>
#include <cstdint>

namespace kaos::crucible::rv64 {

struct alignas(16) Frame {
	std::uint64_t x[31]; // x[i] holds register x(i+1)
	std::uint64_t pc;
	std::uint64_t sstatus;
	std::uint64_t stval;
	std::uint64_t scause;
	std::uint64_t flags;
};
static_assert(sizeof(Frame) == FRAME_SIZE && FRAME_SIZE % 16 == 0);
// NOLINTNEXTLINE(bugprone-implicit-widening-of-multiplication-result): F_X is the assembler's
static_assert(offsetof(Frame, x) == F_X(1) && offsetof(Frame, pc) == F_PC);
static_assert(offsetof(Frame, sstatus) == F_SSTATUS && offsetof(Frame, stval) == F_STVAL);
static_assert(offsetof(Frame, scause) == F_SCAUSE && offsetof(Frame, flags) == F_FLAGS);
static_assert(F_X(31) + 8 == F_PC);
constexpr unsigned reg(unsigned n)
{
	return n - 1;
} // x[reg(10)] is a0

// sstatus.FS and .VS encodings.
enum class XState : std::uint8_t { Off = 0, Initial = 1, Clean = 2, Dirty = 3 };
constexpr XState field_fs(std::uint64_t s)
{
	return XState((s >> SSTATUS_FS_SHIFT) & 3);
}
constexpr XState field_vs(std::uint64_t s)
{
	return XState((s >> SSTATUS_VS_SHIFT) & 3);
}

struct FpArea {
	std::uint64_t f[32]; // the D view
	std::uint64_t fcsr;
};
static_assert(sizeof(FpArea) == 264);
struct VecCsrs {
	std::uint64_t vstart, vl, vtype, vcsr;
};

struct alignas(64) ThreadContext {
	Frame frame;
	FpArea fp;
	VecCsrs vcsr;
	XState fs, vs;
	std::uint8_t pad_[6];
	std::uint64_t fp_serial;
	std::uint64_t vec_serial;
	std::uint64_t vec_ext; // frame number of the external vector area, or 0 (§3.4)
	std::uint8_t reserved_[408];
	std::uint8_t vec_inline[1024];
};
static_assert(offsetof(ThreadContext, fp) == CTX_FP && offsetof(ThreadContext, vcsr) == CTX_VCSR);
static_assert(offsetof(ThreadContext, fs) == 584 && offsetof(ThreadContext, fp_serial) == 592);
static_assert(offsetof(ThreadContext, vec_ext) == 608);
static_assert(offsetof(ThreadContext, vec_inline) == CTX_VEC_INLINE &&
              sizeof(ThreadContext) == CONTEXT_SIZE);

inline constexpr std::uint32_t VEC_INLINE_MAX_VLENB = 32;

// §3.5: fp_owner and vec_owner's special values; koids start at 2.
inline constexpr std::uint64_t OWNER_NONE = 0;
inline constexpr std::uint64_t OWNER_ZERO = 1;

// §3.6. The kernel's linker script gathers them in .ex_table (__ex_table_start/_end).
struct UfixRecord {
	std::uintptr_t start;   // first instruction that may fault
	std::uintptr_t end;     // one past the last
	std::uintptr_t landing; // where to resume
};
static_assert(sizeof(UfixRecord) == 24);

} // namespace kaos::crucible::rv64

#endif
