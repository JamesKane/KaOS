// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What RV64 gives the core's <crucible/context.hpp>: the frame, the causes and their accessors,
// under the names the core uses. Portable, no assembly.
#pragma once

#include "trap.hpp"

namespace kaos::crucible {

using rv64::Access;
using rv64::Cause;
using rv64::FaultKind;
using rv64::Frame;
using rv64::ThreadContext;
using rv64::TrapKind;

using rv64::ctx_init;
using rv64::frame_arg;
using rv64::frame_call_number;
using rv64::frame_call_pc;
using rv64::frame_cause;
using rv64::frame_edited;
using rv64::frame_flags;
using rv64::frame_from_gregs;
using rv64::frame_init_entry;
using rv64::frame_pc;
using rv64::frame_result;
using rv64::frame_rewind_call;
using rv64::frame_rewound;
using rv64::frame_sp;
using rv64::frame_to_gregs;
using rv64::frame_tval;

// LLD-01.2 §4.4: which registers the return to user mode restores.
enum class ExitKind : std::uint8_t { Full, Short, Restart };

// §3.4: above this many bytes a register, the vector area is outside the context record.
inline constexpr std::uint64_t kVecInlineMaxVlenb = rv64::VEC_INLINE_MAX_VLENB;
inline constexpr std::uint64_t kVlenbMax = 2048; // 64 KiB of registers: boot refuses more

} // namespace kaos::crucible
