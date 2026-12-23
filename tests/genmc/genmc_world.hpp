// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// GenmcWorld (LLD-02.8 §4.9): lib/'s atomics as the compiler's own, for GenMC to interpret under a
// memory model of C++ (RC11) or of its compiled code (IMM). Slot copies are plain accesses, so a
// missing order is a data race. `Relax` leaves an order out: the harness's flaws.
#pragma once

#include "kaos/sync/world.hpp"

#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>

namespace genmc {

using kaos::sync::Order;
using u64 = std::uint64_t;

constexpr int gnu(Order o)
{
	return o == Order::relaxed   ? __ATOMIC_RELAXED
	       : o == Order::acquire ? __ATOMIC_ACQUIRE
	       : o == Order::release ? __ATOMIC_RELEASE
	       : o == Order::acq_rel ? __ATOMIC_ACQ_REL
	                             : __ATOMIC_SEQ_CST;
}
inline u64* at(const void* p)
{
	return static_cast<u64*>(const_cast<void*>(p));
}

struct GenmcWorld {
	static u64 load(const void* p, Order o)
	{
		return o == Order::relaxed ? __atomic_load_n(at(p), __ATOMIC_RELAXED)
		                           : __atomic_load_n(at(p), __ATOMIC_ACQUIRE);
	}
	static void store(void* p, u64 v, Order o)
	{
		if (o == Order::relaxed) {
			__atomic_store_n(at(p), v, __ATOMIC_RELAXED);
		} else {
			__atomic_store_n(at(p), v, __ATOMIC_RELEASE);
		}
	}
	static u64 fetch_add(void* p, u64 v, Order o)
	{
		switch (o) {
		case Order::relaxed:
			return __atomic_fetch_add(at(p), v, __ATOMIC_RELAXED);
		case Order::acquire:
			return __atomic_fetch_add(at(p), v, __ATOMIC_ACQUIRE);
		case Order::release:
			return __atomic_fetch_add(at(p), v, __ATOMIC_RELEASE);
		default:
			return __atomic_fetch_add(at(p), v, __ATOMIC_ACQ_REL);
		}
	}
	static u64 exchange(void* p, u64 v, Order)
	{
		return __atomic_exchange_n(at(p), v, __ATOMIC_ACQ_REL);
	}
	static u64 fetch_max(void* p, u64 v, Order)
	{
		return __atomic_fetch_max(at(p), v, __ATOMIC_ACQ_REL);
	}
	static void fence(Order o)
	{
		if (o == Order::seq_cst) {
			__atomic_thread_fence(__ATOMIC_SEQ_CST);
		} else {
			__atomic_thread_fence(__ATOMIC_ACQ_REL);
		}
	}
	static void lock(void* p)
	{
		while (__atomic_exchange_n(at(p), 1, __ATOMIC_ACQUIRE) != 0) {
		}
	}
	static void unlock(void* p) { __atomic_store_n(at(p), 0, __ATOMIC_RELEASE); }
	static void copy(void* to, const void* from, std::size_t n)
	{
		for (std::size_t i = 0; i < n / 8; i++) {
			static_cast<u64*>(to)[i] = static_cast<const u64*>(from)[i];
		}
	}
	static void signal(unsigned n) { __atomic_fetch_add(&bells[n], 1, __ATOMIC_RELAXED); }
	static void assert_failed(const char*, int, const char*) { assert(!"an assertion of lib/"); }

	// The kernel's part, as weak as it can be: a count per doorbell. A sleeper that nobody will
	// wake is a liveness violation (--check-liveness).
	static inline u64 bells[2];
	static u64 heard(unsigned n) { return __atomic_load_n(&bells[n], __ATOMIC_RELAXED); }
	static void sleep(unsigned n, u64 heard)
	{
		while (__atomic_load_n(&bells[n], __ATOMIC_RELAXED) == heard) {
		}
	}
};
static_assert(kaos::sync::RingWorld<GenmcWorld>);

} // namespace genmc
