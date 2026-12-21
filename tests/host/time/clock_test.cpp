// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel clock (M2.timer; LLD-02.1 §4.9, LLD-02.5 §4): the mult/shift conversion against
// exact arithmetic, the round trip that keeps a timer from firing early, and CoreClock on
// Crucible-Host's virtual clock with and without Sstc.
//
// Control (KAOS_CLOCK_FLAW_ROUND_DOWN, ns_to_ticks truncating): never_early must report a tick
// that lands before its deadline.
#include "../support/host_test.hpp"

#include <cstdint>
#include <random>
#include <time/clock.hpp>

using namespace kaos::crucible::host;
namespace kt = kaos::core::time;
using u64 = std::uint64_t;

namespace {

using u128 = unsigned __int128;

constexpr u64 kRates[] = {1,          1'000'000,  3'579'545,     10'000'000,
                          24'000'000, 25'000'000, 1'000'000'000, 4'000'000'000};

struct HostTime {
	HostMachine& m;
	u64 time_now() { return m.time_now(); }
	void timer_arm(u64 t) { m.timer_arm(t); }
};

} // namespace

// mult is round(10^9 << 32 / hz), and the wide division agrees with __int128's.
KTEST_CASE(clock, mult)
{
	for (const u64 hz : kRates) {
		const kt::Clock c = kt::clock_for(hz);
		const u128 exact = (u128{1'000'000'000} << 32);
		CHECK(c.shift == 32);
		CHECK(c.mult == u64((exact + hz / 2) / hz));
	}
	CHECK(kt::clock_for(0).mult == 0);
	std::mt19937_64 rng(kt_.seed + 7);
	for (int i = 0; i < 100'000; i++) {
		const u64 d = rng() | 1;
		const u64 hi = rng() % d;
		const u64 lo = rng();
		const kt::QuotRem r = kt::div_wide(hi, lo, d);
		const u128 n = (u128{hi} << 64) | lo;
		CHECK(r.q == u64(n / d) && r.r == u64(n % d));
		if (kt_.failed()) {
			return;
		}
	}
}

// A second of ticks is a second within the rounding of mult: 1 ns at these rates.
KTEST_CASE(clock, one_second)
{
	for (const u64 hz : kRates) {
		const kt::Clock c = kt::clock_for(hz);
		const u64 s = kt::ticks_to_ns(c, hz);
		CHECK_MSG(s >= 999'999'999 && s <= 1'000'000'001, "a second of ticks is not a second");
		// a day of ticks keeps its error under a microsecond per second
		const u64 day = kt::ticks_to_ns(c, hz * 86'400);
		const u64 want = 86'400'000'000'000;
		CHECK((day > want ? day - want : want - day) < 86'400'000);
	}
}

// ns_to_ticks is the first tick at which the clock reads at least ns: never early (the timer
// cannot fire before its deadline by the kernel's own clock), and never a tick late.
KTEST_CASE(clock, never_early)
{
	std::mt19937_64 rng(kt_.seed + 11);
	for (const u64 hz : kRates) {
		const kt::Clock c = kt::clock_for(hz);
		for (int i = 0; i < 20'000; i++) {
			const u64 ns = i < 1000 ? u64(i) : rng() >> (rng() % 40);
			const u64 t = kt::ns_to_ticks(c, ns);
			if (t == kt::kNever) {
				continue;
			}
			CHECK_MSG(kt::ticks_to_ns(c, t) >= ns, "a tick lands before its deadline");
			CHECK(t == 0 || kt::ticks_to_ns(c, t - 1) < ns);
			if (kt_.failed()) {
				return;
			}
		}
	}
	CHECK(kt::ns_to_ticks(kt::clock_for(10'000'000), kt::kNever) == kt::kNever);
	CHECK(kt::ns_to_ticks(kt::clock_for(4'000'000'000), kt::kNever - 1) == kt::kNever);
}

// CoreClock on the virtual machine: armed at a deadline, the interrupt arrives no earlier; take
// disarms; a stale interrupt re-arms; an unchanged deadline is not written twice.
KAOS_HOST_TEST(clock, core_clock, MachineBuilder::qemu_virt().cores(1).timebase(3'579'545))
{
	REQUIRE(m.boot().error == kaos::boot::Error::Ok);
	HostTime p{m};
	kt::CoreClock<HostTime> clk{p, kt::clock_for(m.facts().timebase_hz)};
	u64 deadline = 0;
	int fired = 0, due = 0;
	m.set_upcall([&](std::uint32_t, const Delivery& d) {
		if (d.cause != Cause::timer) {
			return;
		}
		++fired;
		if (clk.take()) {
			++due;
			CHECK_MSG(clk.now() >= deadline, "a due timer before its deadline");
		}
	});
	m.on_core(0, [&] {
		deadline = 1'000'001;
		clk.arm(deadline);
		clk.arm(deadline);
	});
	CHECK(m.record().count(Kind::timer_arm) == 1);
	CHECK(m.run_until_quiescent() == RunResult::quiescent);
	CHECK(fired == 1 && due == 1);
	CHECK(clk.armed() == kt::kNever && m.core(0).timer_compare == kt::kNever);

	// Stale: the deadline moved later after the compare was written for an earlier one.
	m.on_core(0, [&] {
		deadline = clk.now() + 1000;
		clk.arm(deadline);
		m.timer_arm(m.time_now() + 1); // the earlier compare still in the register
	});
	CHECK(m.run_until_quiescent() == RunResult::quiescent);
	CHECK(fired == 3 && due == 2);
	CHECK(clk.fires() == 3);
}

// Without Sstc the same arm is SBI TIME's set_timer.
KAOS_HOST_TEST(clock, sbi_path, MachineBuilder::qemu_virt().feature(Feature::sstc, false))
{
	REQUIRE(m.boot().error == kaos::boot::Error::Ok);
	HostTime p{m};
	kt::CoreClock<HostTime> clk{p, kt::clock_for(m.facts().timebase_hz)};
	m.on_core(0, [&] { clk.arm(5000); });
	CHECK(m.record().count(Kind::timer_arm) == 0 && m.record().count(Kind::sbi_call) == 1);
}
