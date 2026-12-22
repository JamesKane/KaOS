// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The trap path's C++ face (LLD-01.2 §4.4, §4.5, §4.8, §4.9, §5): scause decoding, the fixup
// lookup, the exit sstatus, the frame accessors and the FP and vector switch. The pure parts are
// constexpr and built for the host too (trap_test); the rest is declared for the kernel.
#pragma once

#include "frame.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace kaos::crucible::rv64 {

using u8 = std::uint8_t;
using u64 = std::uint64_t;

// ---- §4.8 ------------------------------------------------------------------------------------
enum class TrapKind : u8 { Call, Timer, Software, External, Fault, Ignore };
enum class Access : u8 { Read, Write, Execute };
enum class FaultKind : u8 { // numbered by LLD-02.1
	Unmapped = 0,
	Permission = 1,
	Bus = 2,
	Illegal = 3,
	Breakpoint = 4,
	Misaligned = 5,
	ControlFlow = 6,
	HardwareError = 7,
};
struct Cause {
	TrapKind kind;
	FaultKind fault; // when kind == Fault
	Access access;
	bool translation; // a page fault: the core decides Unmapped or Permission
	bool unexpected;  // a cause U-mode cannot raise, or an unknown interrupt: logged
	u64 address;      // stval for memory faults, else pc
};

inline constexpr u64 SCAUSE_INTERRUPT = u64(1) << 63;

// A trap from U-mode, as §4.8's table maps it. `pc` is the frame's (already past an ecall).
constexpr Cause decode(u64 scause, u64 stval, u64 pc)
{
	Cause c{TrapKind::Fault, FaultKind::Illegal, Access::Read, false, false, pc};
	const u64 code = scause & ~SCAUSE_INTERRUPT;
	if (scause & SCAUSE_INTERRUPT) {
		switch (code) {
		case 1:
			c.kind = TrapKind::Software;
			break;
		case 5:
			c.kind = TrapKind::Timer;
			break;
		case 9:
			c.kind = TrapKind::External;
			break;
		case 13:
			c.kind = TrapKind::Ignore;
			break; // LCOFI: P1 disables LCOFIE
		default:
			c.kind = TrapKind::Ignore;
			c.unexpected = true;
			break;
		}
		return c;
	}
	auto mem = [&](FaultKind f, Access a, bool tr) {
		c.fault = f;
		c.access = a;
		c.translation = tr;
		c.address = stval;
	};
	switch (code) {
	case 0:
		mem(FaultKind::Misaligned, Access::Execute, false);
		break;
	case 1:
		mem(FaultKind::Bus, Access::Execute, false);
		break;
	case 2:
		c.fault = FaultKind::Illegal;
		break;
	case 3:
		c.fault = FaultKind::Breakpoint;
		break;
	case 4:
		mem(FaultKind::Misaligned, Access::Read, false);
		break;
	case 5:
		mem(FaultKind::Bus, Access::Read, false);
		break;
	case 6:
		mem(FaultKind::Misaligned, Access::Write, false);
		break;
	case 7:
		mem(FaultKind::Bus, Access::Write, false);
		break;
	case 8:
		c.kind = TrapKind::Call;
		break;
#ifndef KAOS_TRAP_FLAW_DECODE
	case 12:
		mem(FaultKind::Unmapped, Access::Execute, true);
		break;
	case 13:
		mem(FaultKind::Unmapped, Access::Read, true);
		break;
#else
	// The control of trap_test: a load page fault decoded as an instruction fetch.
	case 12:
	case 13:
		mem(FaultKind::Unmapped, Access::Execute, true);
		break;
#endif
	case 15:
		mem(FaultKind::Unmapped, Access::Write, true);
		break;
	case 18:
		c.fault = FaultKind::ControlFlow;
		break;
	case 19:
		c.fault = FaultKind::HardwareError;
		break;
	default:
		c.fault = FaultKind::Illegal;
		c.unexpected = true;
		break;
	}
	return c;
}

// ---- §4.5: the fixup lookup ------------------------------------------------------------------
// The record whose [start, end) holds pc, or nullptr. `any` is the guard table (every exception);
// the user-copy table answers only access and page faults (5, 7, 13, 15).
constexpr const UfixRecord* find_fixup(std::span<const UfixRecord> table, u64 pc)
{
	for (const auto& r : table) {
		if (pc >= r.start && pc < r.end) {
			return &r;
		}
	}
	return nullptr;
}
constexpr bool usercopy_cause(u64 scause)
{
	return scause == 5 || scause == 7 || scause == 13 || scause == 15;
}
// The status word a copy returns: bit 0 a fault, bit 1 a write.
constexpr u64 usercopy_status(u64 scause)
{
	return 1 | (u64(scause == 7 || scause == 15) << 1);
}
constexpr u64 guard_status(u64 scause)
{
	return 1 | (scause << 8);
}

// ---- §4.4: the exit sstatus ------------------------------------------------------------------
constexpr u64 compose_sstatus(u64 now, XState fs, XState vs)
{
	u64 s = now;
	// The SSTATUS_* macros are int, shared with the assembly: widen each before the bit work.
	s &= ~(u64{SSTATUS_SIE} | u64{SSTATUS_SPP} | u64{SSTATUS_SUM} | u64{SSTATUS_MXR} |
	       u64{SSTATUS_FS_MASK} | u64{SSTATUS_VS_MASK});
	s |= u64{SSTATUS_SPIE}; // interrupts on in U-mode after sret
	s |= u64(fs) << SSTATUS_FS_SHIFT;
	s |= u64(vs) << SSTATUS_VS_SHIFT;
	return s; // UXL, UBE and the rest as the hart holds them
}

// ---- §5: the frame as the core sees it ---------------------------------------------------------
constexpr u64& frame_pc(Frame& f)
{
	return f.pc;
}
constexpr u64& frame_sp(Frame& f)
{
	return f.x[reg(2)];
}
constexpr u64& frame_arg(Frame& f, unsigned i)
{
	return f.x[reg(10 + i)];
} // a0..a5
constexpr u64& frame_result(Frame& f, unsigned i)
{
	return f.x[reg(10 + i)];
} // a0..a4
constexpr u64 frame_call_number(const Frame& f)
{
	return f.x[reg(17)];
} // a7
constexpr void frame_rewind_call(Frame& f)
{
	f.pc -= ECALL_LEN;
	f.flags |= FLAG_REWOUND;
}
constexpr bool frame_rewound(const Frame& f)
{
	return (f.flags & FLAG_REWOUND) != 0;
}
// Where a thread in a call that can be made again is, for a debugger: at its ecall, rewound or not.
constexpr u64 frame_call_pc(const Frame& f)
{
	return (f.flags & (u64{FLAG_SYSCALL} | FLAG_REWOUND)) == FLAG_SYSCALL ? f.pc - ECALL_LEN : f.pc;
}
constexpr u64 frame_flags(const Frame& f)
{
	return f.flags & (u64{FLAG_SHORT} | FLAG_REWOUND);
}
constexpr u64 frame_cause(const Frame& f)
{
	return f.scause;
}
constexpr u64 frame_tval(const Frame& f)
{
	return f.stval;
}
// Every register has been written from outside: none is stale, and no call is to be made again.
constexpr void frame_edited(Frame& f)
{
	f.flags &= ~(u64{FLAG_SYSCALL} | FLAG_SHORT | FLAG_REWOUND);
}
// Words 0-31: x1..x31 then pc. The set ignores nothing else: sstatus, stval, scause and flags
// are never written from user space (§3.1).
constexpr void frame_user_view_get(const Frame& f, std::span<u64, 32> out)
{
	for (unsigned i = 0; i < 31; i++) {
		out[i] = f.x[i];
	}
	out[31] = f.pc;
}
constexpr void frame_user_view_set(Frame& f, std::span<const u64, 32> in)
{
	for (unsigned i = 0; i < 31; i++) {
		f.x[i] = in[i];
	}
	f.pc = in[31];
}
constexpr void frame_init_entry(Frame& f, u64 pc, u64 sp, u64 a0, u64 a1, u64 a2, u64 tp)
{
	f = Frame{};
	f.pc = pc;
	f.x[reg(2)] = sp;
	f.x[reg(4)] = tp;
	f.x[reg(10)] = a0;
	f.x[reg(11)] = a1;
	f.x[reg(12)] = a2;
}

// §4.12: the mcontext rotation, __gregs[0] = pc, __gregs[n] = xn.
constexpr void frame_to_gregs(const Frame& f, std::span<u64, 32> g)
{
	g[0] = f.pc;
	for (unsigned n = 1; n < 32; n++) {
		g[n] = f.x[n - 1];
	}
}
constexpr void frame_from_gregs(Frame& f, std::span<const u64, 32> g)
{
	f.pc = g[0];
	for (unsigned n = 1; n < 32; n++) {
		f.x[n - 1] = g[n];
	}
}

// ---- §4.9: the FP and vector switch, generic over the save routines ---------------------------
struct Owner {
	u64 koid, serial;
	friend constexpr bool operator==(const Owner&, const Owner&) = default;
};
inline constexpr Owner OWNER_IS_NONE{OWNER_NONE, 0};
inline constexpr Owner OWNER_IS_ZERO{OWNER_ZERO, 0};

struct CoreCtx { // the core record's §3.5 words, as a value
	Owner fp, vec;
};

// Hw: fp_save(FpArea&), fp_restore(const FpArea&), fp_zero(), vec_save(ThreadContext&),
// vec_restore(const ThreadContext&), vec_zero(): the routines of §4.10, or a test's recorder.
template <class Hw> void ctx_leave(Hw& hw, CoreCtx& c, ThreadContext& t, u64 koid)
{
	if (field_fs(t.frame.sstatus) == XState::Dirty) {
		hw.fp_save(t.fp);
		t.fs = XState::Clean;
		t.frame.sstatus =
		    (t.frame.sstatus & ~u64(SSTATUS_FS_MASK)) | (u64(XState::Clean) << SSTATUS_FS_SHIFT);
		++t.fp_serial;
		c.fp = {koid, t.fp_serial};
	}
	if (field_vs(t.frame.sstatus) == XState::Dirty) {
		hw.vec_save(t);
		t.vs = XState::Clean;
		t.frame.sstatus =
		    (t.frame.sstatus & ~u64(SSTATUS_VS_MASK)) | (u64(XState::Clean) << SSTATUS_VS_SHIFT);
		++t.vec_serial;
		c.vec = {koid, t.vec_serial};
	}
}

template <class Hw> void ctx_enter(Hw& hw, CoreCtx& c, const ThreadContext& t, u64 koid)
{
	switch (t.fs) {
	case XState::Initial:
		if (c.fp != OWNER_IS_ZERO) {
			hw.fp_zero();
			c.fp = OWNER_IS_ZERO;
		}
		break;
	case XState::Clean:
		if (c.fp != Owner{koid, t.fp_serial}) {
			hw.fp_restore(t.fp);
			c.fp = {koid, t.fp_serial};
		}
		break;
	default:
		break;
	}
	switch (t.vs) {
	case XState::Initial:
		if (c.vec != OWNER_IS_ZERO) {
			hw.vec_zero();
			c.vec = OWNER_IS_ZERO;
		}
		break;
	case XState::Clean:
		if (c.vec != Owner{koid, t.vec_serial}) {
			hw.vec_restore(t);
			c.vec = {koid, t.vec_serial};
		}
		break;
	default:
		break;
	}
}

// The state the exit gives the thread: Dirty while its registers on this core are newer than its
// record (it was resumed without a switch-out since it last wrote them), else its record's.
constexpr XState exit_fs(const ThreadContext& t)
{
	return field_fs(t.frame.sstatus) == XState::Dirty ? XState::Dirty : t.fs;
}
constexpr XState exit_vs(const ThreadContext& t)
{
	return field_vs(t.frame.sstatus) == XState::Dirty ? XState::Dirty : t.vs;
}

constexpr void ctx_init(ThreadContext& t, bool machine_has_v)
{
	t = ThreadContext{};
	t.fs = XState::Initial;
	t.vs = machine_has_v ? XState::Initial : XState::Off;
}

} // namespace kaos::crucible::rv64
