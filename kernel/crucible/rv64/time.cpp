// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The RV64 timer: see time.hpp.
#include "time.hpp"

#include "console.hpp"

namespace kaos::crucible {
namespace {

constexpr u64 kSieStie = u64{1} << 5;
constexpr u64 kEidTime = 0x54494D45, kEidLegacySetTimer = 0;

enum class Path : u8 { Sstc, SbiTime, SbiLegacy };

constinit Path g_path = Path::SbiLegacy;
constinit KernelTimePlatform g_platform{};
constinit KernelClock g_clock0{g_platform, {}};

void sbi_set_timer(u64 eid, u64 ticks)
{
	register u64 a0 asm("a0") = ticks;
	register u64 a1 asm("a1") = 0;
	register u64 a6 asm("a6") = 0;
	register u64 a7 asm("a7") = eid;
	asm volatile("ecall" : "+r"(a0), "+r"(a1) : "r"(a6), "r"(a7) : "memory");
}

} // namespace

void timer_arm(u64 ticks)
{
	switch (g_path) {
	case Path::Sstc:
		asm volatile("csrw 0x14d, %0" : : "r"(ticks)); // stimecmp (Sstc)
		break;
	case Path::SbiTime:
		sbi_set_timer(kEidTime, ticks);
		break;
	case Path::SbiLegacy:
		sbi_set_timer(kEidLegacySetTimer, ticks);
		break;
	}
}

KernelClock& core0_clock()
{
	return g_clock0;
}

void timer_init(u64 timebase_hz, bool sstc)
{
	g_path = sstc ? Path::Sstc : console::sbi().time ? Path::SbiTime : Path::SbiLegacy;
	g_clock0.set_clock(core::time::clock_for(timebase_hz));
	timer_arm(core::time::kNever);
	asm volatile("csrs sie, %0" : : "r"(kSieStie));
}

bool timer_sstc()
{
	return g_path == Path::Sstc;
}

const char* timer_kind()
{
	return g_path == Path::Sstc ? "sstc" : g_path == Path::SbiTime ? "sbi-time" : "sbi-legacy";
}

} // namespace kaos::crucible
