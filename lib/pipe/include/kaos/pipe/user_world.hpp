// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The machine's own atomics, for the programs at a pipe's ends.
#pragma once

#include "kaos/pipe/queue.hpp"

#include <kaos/ring/user_world.hpp>

namespace kaos::pipe {

struct UserWorld : ring::UserWorld {
	using u32 = std::uint32_t;
	static u32 load32(const u32* p, Order o) { return __atomic_load_n(p, gnu(o)); }
	static void store32(u32* p, u32 v, Order o) { __atomic_store_n(p, v, gnu(o)); }
	static u32 fetch_add32(u32* p, u32 v, Order o) { return __atomic_fetch_add(p, v, gnu(o)); }
	static u32 fetch_or32(u32* p, u32 v, Order o) { return __atomic_fetch_or(p, v, gnu(o)); }
	static u32 exchange32(u32* p, u32 v, Order o) { return __atomic_exchange_n(p, v, gnu(o)); }
	static u64 fetch_or(void* p, u64 v, Order o) { return __atomic_fetch_or(at(p), v, gnu(o)); }
	static u64 fetch_and(void* p, u64 v, Order o) { return __atomic_fetch_and(at(p), v, gnu(o)); }
	static bool cas(void* p, u64 expected, u64 wanted, Order o)
	{
		return __atomic_compare_exchange_n(at(p), &expected, wanted, false, gnu(o),
		                                   __ATOMIC_RELAXED);
	}
};
using UserQueue = Queue<UserWorld>;

} // namespace kaos::pipe
