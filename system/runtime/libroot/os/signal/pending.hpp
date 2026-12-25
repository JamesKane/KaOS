// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Which signals wait, and whether a thread would take them (LLD-10.2 §4.2). A sent signal waits
// while every user thread blocks it. It knows nothing of the kernel, so the host tests it.
#pragma once

#include <stdint.h>

namespace kaos::root {

inline constexpr int kSignals = 32; // 1 to 31; bit n of a set is signal n

constexpr uint64_t bit_of(int signal)
{
	return uint64_t{1} << unsigned(signal);
}
inline constexpr uint64_t kAllSignals = 0xFFFF'FFFE;

class Pending
{
  public:
	// A thread's mask comes, goes or changes. The answer: the signals that somebody takes from
	// now on and nobody took before.
	uint64_t add_thread(uint64_t mask) { return change(kAllSignals, mask); }
	void remove_thread(uint64_t mask) { (void)change(mask, kAllSignals); }
	uint64_t change(uint64_t was, uint64_t now)
	{
		uint64_t first = 0;
		for (uint64_t closed = now & ~was & kAllSignals; closed != 0; closed &= closed - 1) {
			__atomic_fetch_sub(&open_[__builtin_ctzll(closed)], 1, __ATOMIC_SEQ_CST);
		}
		for (uint64_t opened = was & ~now & kAllSignals; opened != 0; opened &= opened - 1) {
			const int n = __builtin_ctzll(opened);
#ifdef KAOS_ROOT_FLAW_NOT_OPENED
			if (was != kAllSignals) {
				continue;
			}
#endif
			if (__atomic_fetch_add(&open_[n], 1, __ATOMIC_SEQ_CST) == 0) {
				first |= bit_of(n);
			}
		}
		return first;
	}
	bool open(int n) const { return __atomic_load_n(&open_[n], __ATOMIC_SEQ_CST) != 0; }

	void post(uint64_t signals) { __atomic_fetch_or(&bits_, signals, __ATOMIC_SEQ_CST); }
	uint64_t bits() const { return __atomic_load_n(&bits_, __ATOMIC_SEQ_CST); }
	// Those of `signals` that waited, taken: nobody else gets them.
	uint64_t take(uint64_t signals)
	{
		return __atomic_fetch_and(&bits_, ~signals, __ATOMIC_SEQ_CST) & signals;
	}
	// The lowest that waits, is in `among` and has a thread that takes it; 0: none.
	int next(uint64_t among = kAllSignals)
	{
		for (uint64_t b = bits() & among; b != 0; b &= b - 1) {
			const int n = __builtin_ctzll(b);
			if (open(n) && take(bit_of(n)) != 0) {
				return n;
			}
		}
		return 0;
	}

  private:
	uint32_t open_[kSignals] = {}; // user threads that do not block it
	uint64_t bits_ = 0;
};

} // namespace kaos::root
