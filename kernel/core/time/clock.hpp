// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel clock (LLD-02.1 §4.9, LLD-02.5 §4, LLD-01.4 §4.1): ticks of `rdtime` to monotonic
// nanoseconds, and a core's one compare register behind `arm` and `take`. Portable over a
// platform `P`, which the kernel binds to the RV64 Crucible (`stimecmp` or SBI `set_timer`) and
// Crucible-Host to its virtual clock, so the host tests run this code unchanged.
//
// P provides:   u64 time_now();   void timer_arm(u64 ticks);   (ticks absolute; ~0: disarmed)
//
// KAOS_CLOCK_FLAW_ROUND_DOWN builds clock_test's control: ns_to_ticks truncates.
#pragma once

#include <cstdint>

namespace kaos::core::time {

using u32 = std::uint32_t;
using u64 = std::uint64_t;

inline constexpr u64 kNever = ~u64{0};

// ns = (ticks * mult) >> shift, with a 128-bit product. The kernel chooses shift = 32 and
// mult = round(10^9 << 32 / hz) (LLD-02.1 §4.9); the support page publishes the three values.
struct Clock {
	u64 hz = 0;
	u64 mult = 0;
	u32 shift = 0;
};

// 10^9 << 32 fits in 64 bits, so mult needs no wide division.
constexpr Clock clock_for(u64 hz)
{
	constexpr u64 kScaled = u64{1'000'000'000} << 32;
	return {hz, hz == 0 ? 0 : (kScaled + hz / 2) / hz, 32};
}

// (hi:lo) / d and its remainder, for hi < d (the quotient fits in 64 bits): restoring division,
// a bit at a time. The kernel links no compiler runtime, so no 128-bit `/`.
struct QuotRem {
	u64 q, r;
};
constexpr QuotRem div_wide(u64 hi, u64 lo, u64 d)
{
	u64 rem = hi, q = 0;
	for (u32 i = 64; i-- > 0;) {
		const bool carry = (rem >> 63) != 0;
		rem = (rem << 1) | ((lo >> i) & 1U);
		q <<= 1;
		if (carry || rem >= d) {
			rem -= d;
			q |= 1;
		}
	}
	return {q, rem};
}

constexpr u64 ticks_to_ns(const Clock& c, u64 ticks)
{
	return static_cast<u64>((static_cast<unsigned __int128>(ticks) * c.mult) >> c.shift);
}

// The first tick at which ticks_to_ns reaches `ns`: the smallest t with t * mult >= ns << shift,
// so a timer armed there never fires before `ns` by the kernel's own clock. kNever stays kNever,
// as does a tick count past 64 bits.
constexpr u64 ns_to_ticks(const Clock& c, u64 ns)
{
	if (ns == kNever || c.mult == 0) {
		return kNever;
	}
	const u64 hi = c.shift == 0 ? 0 : ns >> (64 - c.shift);
	const u64 lo = ns << c.shift;
	if (hi >= c.mult) {
		return kNever; // the quotient needs more than 64 bits
	}
	const QuotRem t = div_wide(hi, lo, c.mult);
#if defined(KAOS_CLOCK_FLAW_ROUND_DOWN)
	return t.q;
#endif
	return t.r == 0 ? t.q : t.q >= kNever - 1 ? kNever : t.q + 1;
}

// One core's clock and compare (LLD-02.5 §4.5's `reprogram` and `on_timer` sit on it).
template <class P> class CoreClock
{
  public:
	constexpr CoreClock(P& p, Clock c) : p_(p), clock_(c) {}

	u64 now() const { return ticks_to_ns(clock_, p_.time_now()); }

	// The next deadline in ns, or kNever. The compare is written only when the deadline moves.
	void arm(u64 when_ns)
	{
		if (when_ns == armed_) {
			return;
		}
		armed_ = when_ns;
		p_.timer_arm(ns_to_ticks(clock_, when_ns));
	}

	// LLD-01.4 §4.1's timer_take: the compare fired. It is disarmed, which lowers the pending
	// bit (Sstc: stimecmp past now; SBI: set_timer), and the caller learns whether its deadline
	// was due. A stale interrupt (armed later since it was raised) re-arms the compare.
	bool take()
	{
		++fires_;
		const u64 want = armed_;
		armed_ = kNever;
		if (want != kNever && now() < want) {
			arm(want);
			return false;
		}
		p_.timer_arm(kNever);
		return want != kNever;
	}

	// Boot: the rate, once the devicetree is read (before any arm).
	void set_clock(Clock c) { clock_ = c; }

	u64 armed() const { return armed_; }
	u64 fires() const { return fires_; }
	const Clock& clock() const { return clock_; }

  private:
	P& p_;
	Clock clock_;
	u64 armed_ = kNever;
	u64 fires_ = 0;
};

} // namespace kaos::core::time
