// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a ring asks of the hardware, for programs (LLD-02.9 §4.10). The other side may be hostile
// and write while this one reads: each word of a slot is loaded once.
#pragma once

#include <kaos/ring/ring.hpp>
#include <optional>

namespace kaos::ring {

struct UserWorld {
	static u64* at(const void* p) { return static_cast<u64*>(const_cast<void*>(p)); }
	static constexpr int gnu(Order o)
	{
		return o == Order::relaxed   ? __ATOMIC_RELAXED
		       : o == Order::acquire ? __ATOMIC_ACQUIRE
		       : o == Order::release ? __ATOMIC_RELEASE
		       : o == Order::acq_rel ? __ATOMIC_ACQ_REL
		                             : __ATOMIC_SEQ_CST;
	}
	static u64 load(const void* p, Order o) { return __atomic_load_n(at(p), gnu(o)); }
	static void store(void* p, u64 v, Order o) { __atomic_store_n(at(p), v, gnu(o)); }
	static u64 fetch_add(void* p, u64 v, Order o) { return __atomic_fetch_add(at(p), v, gnu(o)); }
	static u64 exchange(void* p, u64 v, Order o) { return __atomic_exchange_n(at(p), v, gnu(o)); }
	static u64 fetch_max(void* p, u64 v, Order o) { return __atomic_fetch_max(at(p), v, gnu(o)); }
	static void fence(Order o) { __atomic_thread_fence(gnu(o)); }
	static void lock(void*) {}
	static void unlock(void*) {}
	static void signal(unsigned) {}
	static void assert_failed(const char*, int, const char*) { __builtin_trap(); }
	static void copy(void* to, const void* from, std::size_t n)
	{
		for (std::size_t i = 0; i < n; i += 8) {
			store(static_cast<std::byte*>(to) + i,
			      load(static_cast<const std::byte*>(from) + i, Order::relaxed), Order::relaxed);
		}
	}
};
static_assert(sync::RingWorld<UserWorld>);

// A ring that its owner says is attached; without it there is nothing to go on with.
template <class T> T& there(std::optional<T>& ring)
{
	if (!ring) {
		__builtin_trap();
	}
	return *ring;
}

} // namespace kaos::ring
