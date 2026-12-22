// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The trap path's kernel interface (LLD-01.2 §5): the upcall, exit_to_user, the FP and vector
// switch over the core record, user-range validation, and the boot probes (LLD-01.3 §4.7).
#pragma once

#include "context.hpp"
#include "core_offsets.hpp"

#include <crucible/barrier.hpp>
#include <sched/slots.hpp>

namespace kaos::boot {
struct BootFacts;
}

namespace kaos::crucible {

using core::sched::ThreadSlot;

// The trap self-test sees each trap before the core does; it must not return.
using TrapTap = void (*)(Core&, const Cause&, Frame&);
void set_trap_tap(TrapTap tap); // null: none

// On each hart: stvec, sscratch = 0, no FP or vector owner. The record has its stack words.
void trap_init(Core& c);

// §4.4: `t` runs on this core now. The core must have left the thread it last ran.
[[noreturn]] void exit_to_user(Core& c, ThreadSlot& t, ExitKind k);

// §4.9's switch-out: `t`'s registers go to its record, and it may run on another core.
void ctx_leave(Core& c, ThreadSlot& t);

// The harts' vlenb (0 without V). Past kVlenbMax (64 KiB of registers) V stays off.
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
