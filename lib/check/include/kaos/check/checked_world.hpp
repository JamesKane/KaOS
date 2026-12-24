// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// CheckedWorld and SCWorld (LLD-02.8 §5.2). Inside a model thread, an access to a registered
// region is submitted to the checker, which may switch threads before it runs; outside a model
// thread (a model's `reset`) or on memory that is not the model's (a thread's private buffers),
// the access is the hardware's.
#pragma once

#include "kaos/check/checker.hpp"
#include "kaos/sync/world.hpp"

#include <cstddef>
#include <cstdint>

namespace kaos::check {

namespace detail {
std::uint64_t world_load(const void* p, Order o);
void world_store(void* p, std::uint64_t v, Order o);
// 0 add, 1 exchange, 2 max, 7 or, 8 and
std::uint64_t world_rmw(void* p, int kind, std::uint64_t v, Order o);
bool world_cas(void* p, std::uint64_t expect, std::uint64_t want, Order o);
void world_fence(Order o); // acquire, release, acq_rel or seq_cst
bool world_cas32(std::uint32_t* p, std::uint32_t expect, std::uint32_t want, Order o);
std::uint32_t world_load32(const std::uint32_t* p, Order o);
// 0 add, 1 store or exchange, 2 or
std::uint32_t world_rmw32(std::uint32_t* p, int kind, std::uint32_t v, Order o);
void world_lock(void* p, Order o);
void world_copy(void* to, const void* from, std::size_t n);
[[noreturn]] void world_assert_failed(const char* file, int line, const char* what);
} // namespace detail

inline constexpr std::uint64_t kDefaultPinLimit = 0xFFFF - 9;

// The orders the code names.
struct CheckedWorld {
	static std::uint64_t load(const void* p, Order o) { return detail::world_load(p, o); }
	static void store(void* p, std::uint64_t v, Order o) { detail::world_store(p, v, o); }
	static std::uint64_t fetch_add(void* p, std::uint64_t v, Order o)
	{
		return detail::world_rmw(p, 0, v, o);
	}
	static std::uint64_t exchange(void* p, std::uint64_t v, Order o)
	{
		return detail::world_rmw(p, 1, v, o);
	}
	static std::uint64_t fetch_max(void* p, std::uint64_t v, Order o)
	{
		return detail::world_rmw(p, 2, v, o);
	}
	static void fence(Order o) { detail::world_fence(o); }
	static void lock(void* p) { detail::world_lock(p, Order::acquire); }
	static void unlock(void* p) { store(p, 0, Order::release); }
	static void signal(unsigned n) { kernel_add(static_cast<int>(n)); }
	[[noreturn]] static void assert_failed(const char* f, int l, const char* w)
	{
		detail::world_assert_failed(f, l, w);
	}
	static std::uint32_t load32(const std::uint32_t* p, Order o)
	{
		return detail::world_load32(p, o);
	}
	static void store32(std::uint32_t* p, std::uint32_t v, Order o)
	{
		detail::world_rmw32(p, 1, v, o);
	}
	static std::uint32_t fetch_add32(std::uint32_t* p, std::uint32_t v, Order o)
	{
		return detail::world_rmw32(p, 0, v, o);
	}
	static std::uint64_t fetch_or(void* p, std::uint64_t v, Order o)
	{
		return detail::world_rmw(p, 7, v, o);
	}
	static std::uint64_t fetch_and(void* p, std::uint64_t v, Order o)
	{
		return detail::world_rmw(p, 8, v, o);
	}
	static bool cas(void* p, std::uint64_t expect, std::uint64_t want, Order o)
	{
		return detail::world_cas(p, expect, want, o);
	}
	static bool cas32(std::uint32_t* p, std::uint32_t expect, std::uint32_t want, Order o)
	{
		return detail::world_cas32(p, expect, want, o);
	}
	static std::uint32_t fetch_or32(std::uint32_t* p, std::uint32_t v, Order o)
	{
		return detail::world_rmw32(p, 2, v, o);
	}
	static std::uint32_t exchange32(std::uint32_t* p, std::uint32_t v, Order o)
	{
		return detail::world_rmw32(p, 1, v, o);
	}
	// The kernel's pin limit on 4 cores (LLD-02.3 §2.2: 0xFFFF - (2 x cores + 1)).
	static std::uint64_t pin_limit() { return kDefaultPinLimit; }
	static void copy(void* to, const void* from, std::size_t n) { detail::world_copy(to, from, n); }
};

// Every access sequentially consistent, whatever order the code names: lifetime models with no
// ordering question (S2's first model).
struct SCWorld {
	static std::uint64_t load(const void* p, Order)
	{
		return detail::world_load(p, Order::seq_cst);
	}
	static void store(void* p, std::uint64_t v, Order)
	{
		detail::world_store(p, v, Order::seq_cst);
	}
	static std::uint64_t fetch_add(void* p, std::uint64_t v, Order)
	{
		return detail::world_rmw(p, 0, v, Order::seq_cst);
	}
	static std::uint64_t exchange(void* p, std::uint64_t v, Order)
	{
		return detail::world_rmw(p, 1, v, Order::seq_cst);
	}
	static std::uint64_t fetch_max(void* p, std::uint64_t v, Order)
	{
		return detail::world_rmw(p, 2, v, Order::seq_cst);
	}
	static void fence(Order) { detail::world_fence(Order::seq_cst); }
	static void lock(void* p) { detail::world_lock(p, Order::seq_cst); }
	static void unlock(void* p) { detail::world_store(p, 0, Order::seq_cst); }
	static void signal(unsigned n) { kernel_add(static_cast<int>(n)); }
	[[noreturn]] static void assert_failed(const char* f, int l, const char* w)
	{
		detail::world_assert_failed(f, l, w);
	}
	static std::uint32_t load32(const std::uint32_t* p, Order)
	{
		return detail::world_load32(p, Order::seq_cst);
	}
	static void store32(std::uint32_t* p, std::uint32_t v, Order)
	{
		detail::world_rmw32(p, 1, v, Order::seq_cst);
	}
	static std::uint32_t fetch_add32(std::uint32_t* p, std::uint32_t v, Order)
	{
		return detail::world_rmw32(p, 0, v, Order::seq_cst);
	}
	static std::uint64_t fetch_or(void* p, std::uint64_t v, Order)
	{
		return detail::world_rmw(p, 7, v, Order::seq_cst);
	}
	static std::uint64_t fetch_and(void* p, std::uint64_t v, Order)
	{
		return detail::world_rmw(p, 8, v, Order::seq_cst);
	}
	static bool cas(void* p, std::uint64_t expect, std::uint64_t want, Order)
	{
		return detail::world_cas(p, expect, want, Order::seq_cst);
	}
	static std::uint32_t fetch_or32(std::uint32_t* p, std::uint32_t v, Order)
	{
		return detail::world_rmw32(p, 2, v, Order::seq_cst);
	}
	static std::uint32_t exchange32(std::uint32_t* p, std::uint32_t v, Order)
	{
		return detail::world_rmw32(p, 1, v, Order::seq_cst);
	}
	static std::uint64_t pin_limit() { return kDefaultPinLimit; }
	static void copy(void* to, const void* from, std::size_t n) { detail::world_copy(to, from, n); }
};

static_assert(sync::RingWorld<CheckedWorld>);
static_assert(sync::RingWorld<SCWorld>);
static_assert(sync::BitWorld<CheckedWorld>);
static_assert(sync::BitWorld<SCWorld>);

} // namespace kaos::check
