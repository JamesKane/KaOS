// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The budget word (LLD-02.5 §3.4, §4.3): epoch << 48 | ns left in this period. Slices are taken
// from it by compare-exchange and given back only within their epoch, so within one epoch the
// slices out and the time spent never exceed the budget.
#pragma once

#include "slots.hpp"

#include <kaos/sync/world.hpp>

namespace kaos::core::sched {

inline constexpr uint64_t kBudgetLeft = kBudgetMax; // the low 48 bits
constexpr uint64_t budget_word(uint64_t epoch, uint64_t ns)
{
	return epoch << 48 | ns;
}

// Takes at most `want` ns: the epoch and the ns taken, as a budget word; 0 ns if none is left.
template <sync::BitWorld W> uint64_t budget_take(uint64_t* word, uint64_t want)
{
	for (;;) {
		const uint64_t w = W::load(word, sync::Order::acquire);
		const uint64_t left = w & kBudgetLeft;
		const uint64_t s = left < want ? left : want;
		if (s == 0 || W::cas(word, w, w - s, sync::Order::acq_rel)) {
			return budget_word(w >> 48, s);
		}
	}
}

template <sync::BitWorld W, bool Blind = false>
void budget_give_back(uint64_t* word, uint64_t epoch, uint64_t unused)
{
	while (unused != 0) {
		const uint64_t w = W::load(word, sync::Order::relaxed);
#ifndef KAOS_SCHED_FLAW_EPOCH // the control: the old period's time spent in the new one
		if (!Blind && w >> 48 != epoch) {
			return;
		}
#else
		(void)epoch;
#endif
		if (W::cas(word, w, w + unused, sync::Order::release)) {
			return;
		}
	}
}

// What a slice ran past its end, for the timer came late: off what is left of its period.
template <sync::BitWorld W> void budget_charge(uint64_t* word, uint64_t epoch, uint64_t over)
{
	for (;;) {
		const uint64_t w = W::load(word, sync::Order::relaxed);
		const uint64_t left = w & kBudgetLeft;
		const uint64_t s = left < over ? left : over;
		if (w >> 48 != epoch || s == 0 || W::cas(word, w, w - s, sync::Order::relaxed)) {
			return;
		}
	}
}

// Under the context lock: a new epoch with a full budget. Nothing carries over.
template <sync::BitWorld W> void budget_refill(uint64_t* word, uint64_t budget_ns)
{
	const uint64_t epoch = W::load(word, sync::Order::relaxed) >> 48; // only refills move it
	(void)W::exchange(word, budget_word(epoch + 1, budget_ns), sync::Order::acq_rel);
}

} // namespace kaos::core::sched
