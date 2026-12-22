// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The trap path's kernel interface (LLD-01.2 §5): the upcall, exit_to_user, the FP and vector
// switch over the core record, user-range validation, and the boot probes (LLD-01.3 §4.7). The
// core's `enter` replaces set_enter's function when the core exists (M5).
#pragma once

#include "core_offsets.hpp"
#include "trap.hpp"

#include <crucible/barrier.hpp>

namespace kaos::boot {
struct BootFacts;
}

namespace kaos::crucible {

using rv64::Cause;
using rv64::Frame;
using rv64::ThreadContext;

using EnterFn = void (*)(Core&, const Cause&, Frame&); // must not return: it exits to a user
void set_enter(EnterFn fn);

// On each hart: stvec, sscratch = 0, no FP or vector owner. The record has its stack words.
void trap_init(Core& c);

enum class ExitKind : std::uint8_t { Full, Short, Restart };
[[noreturn]] void exit_to_user(Core& c, ThreadContext& t, ExitKind k);

void ctx_leave(Core& c, ThreadContext& t, std::uint64_t koid);
void ctx_enter(Core& c, ThreadContext& t, std::uint64_t koid);

// The harts' vlenb (0 without V); g_vlenb is set only when the kernel can save that much
// (≤ 128 bytes, one frame for an external area).
void set_vlenb(std::uint64_t vlenb);
extern std::uint64_t g_vlenb;
inline std::size_t vec_area_bytes()
{
	return 32 * g_vlenb;
}

// §4.7: the caller's validation before a copy. [u, u + n) inside the user window.
bool user_range_ok(std::uintptr_t u, std::size_t n);

struct CopyResult {
	std::uint64_t address; // the first faulting user address
	std::uint64_t status;  // 0 done; else bit 0, and bit 1 for a write
};

struct TrapStats {
	std::uint64_t fp_saves, fp_restores, fp_zeroes;
	std::uint64_t vec_saves, vec_restores, vec_zeroes;
	std::uint64_t ignored, unexpected;
};
extern TrapStats g_trap_stats;

// On this hart, facts.harts[hart]; sets its senvcfg.
CacheFacts cache_probe(const boot::BootFacts& f, std::uint32_t hart);

} // namespace kaos::crucible

extern "C" {
kaos::crucible::CopyResult copy_from_user(void* dst, std::uintptr_t usrc, std::size_t n);
kaos::crucible::CopyResult copy_to_user(std::uintptr_t udst, const void* src, std::size_t n);
kaos::crucible::CopyResult user_load_u32(std::uintptr_t uaddr, std::uint32_t* out);
kaos::crucible::CopyResult user_zero(std::uintptr_t udst, std::size_t n);
}
