// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// How a bell is armed (LLD-05.4 §4.2): the look at the device and the arming are one step under a
// lock that whoever tells of something takes afterwards. Templates over the world, so that
// tests/model/driver/bells.cpp runs this code in every order.
#pragma once

#include <cstdint>

namespace kaos::driver {

// `Guard` holds the lock from `owner` on. `nothing(result)`: the client has to wait.
template <class W, class Guard, class Owner, class Look, class Nothing>
auto look_and_arm(Owner&& owner, [[maybe_unused]] uint32_t& armed, [[maybe_unused]] bool has_bell,
                  Look&& look, [[maybe_unused]] Nothing&& nothing)
{
	const Guard guard(owner);
	auto result = look();
#ifndef KAOS_GENERIC_FLAW_NO_ARM
	if (has_bell && nothing(result)) {
		W::store(&armed, 1U, W::kRelaxed);
	}
#endif
	return result;
}
// With the lock. True: the bell is to be rung, this once.
template <class W> bool disarm(uint32_t& armed)
{
	if (W::load(&armed, W::kRelaxed) == 0) {
		return false;
	}
	W::store(&armed, 0U, W::kRelaxed);
	return true;
}

// The world as it is.
struct PlainWorld {
	static constexpr int kRelaxed = __ATOMIC_RELAXED;
	static uint32_t load(const uint32_t* at, int /*order*/)
	{
		return __atomic_load_n(at, __ATOMIC_RELAXED);
	}
	static void store(uint32_t* at, uint32_t v, int /*order*/)
	{
		__atomic_store_n(at, v, __ATOMIC_RELAXED);
	}
};

} // namespace kaos::driver
