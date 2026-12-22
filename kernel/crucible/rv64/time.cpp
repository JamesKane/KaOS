// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The RV64 timer: see time.hpp.
#include "time.hpp"

#include "console.hpp"
#include "harts.hpp"
#include "sbi.hpp"

#include <new>

namespace kaos::crucible {
namespace {

constexpr u64 kSieStie = u64{1} << 5;
constexpr u64 kEidLegacySetTimer = 0;

enum class Path : u8 { Sstc, SbiTime, SbiLegacy };

constinit Path g_path = Path::SbiLegacy;
constinit KernelTimePlatform g_platform{};
static_assert(sizeof(KernelClock) <= sizeof(Core::clock_));

} // namespace

void timer_arm(u64 ticks)
{
	switch (g_path) {
	case Path::Sstc:
		asm volatile("csrw 0x14d, %0" : : "r"(ticks)); // stimecmp (Sstc)
		break;
	case Path::SbiTime:
		sbi_call(EID_TIME, 0, ticks);
		break;
	case Path::SbiLegacy:
		sbi_call(kEidLegacySetTimer, 0, ticks);
		break;
	}
}

KernelClock& core_clock()
{
	return *std::launder(reinterpret_cast<KernelClock*>(this_core().clock_));
}

void timer_choose(bool sstc)
{
	g_path = sstc ? Path::Sstc : console::sbi().time ? Path::SbiTime : Path::SbiLegacy;
}

void timer_init(u64 timebase_hz)
{
	::new (this_core().clock_) KernelClock(g_platform, core::time::clock_for(timebase_hz));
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
