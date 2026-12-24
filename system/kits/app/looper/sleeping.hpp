// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// How a looper falls asleep without missing what arrives (LLD-04.3 §4.4). W is the system below,
// Guard holds the queue's lock. The model runs this code.
#pragma once

#include <cstdint>
#include <kaos/sync/order.hpp>

namespace BPrivate {

struct SleepFlaws {
	bool late = false; // `asleep` is set after the lock is let go of
};

// False: there is something, or a source is to be looked at.
template <class W, class Guard, SleepFlaws F = {}, class Lock, class There>
bool fall_asleep(Lock& lock, uint32_t& asleep, There&& there)
{
	{
		const Guard hold(lock);
		if (there()) {
			return false;
		}
		if (!F.late) {
			W::store32(&asleep, 1, kaos::sync::Order::relaxed);
		}
	}
	if (F.late) {
		W::store32(&asleep, 1, kaos::sync::Order::relaxed);
	}
	return true;
}

// Under the queue's lock, with something new in it. True: the looper's signal is to be raised, once
// the lock is let go of.
template <class W> bool wakes(uint32_t& asleep)
{
	if (W::load32(&asleep, kaos::sync::Order::relaxed) == 0) {
		return false;
	}
	W::store32(&asleep, 0, kaos::sync::Order::relaxed);
	return true;
}

} // namespace BPrivate
