// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// NativeWorld (LLD-02.8 §5.2): the hardware's atomics, through std::atomic_ref over the word.
// Host only (regime H: it reports through stdio); the kernel has its own World (kworld.hpp).
// `signal` is the kernel's job and does nothing here.
#pragma once

#include "kaos/sync/world.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <type_traits>

namespace kaos::sync {

namespace detail {
constexpr std::memory_order load_order(Order o)
{
	switch (o) {
	case Order::relaxed:
		return std::memory_order_relaxed;
	case Order::seq_cst:
		return std::memory_order_seq_cst;
	default:
		return std::memory_order_acquire;
	}
}
constexpr std::memory_order store_order(Order o)
{
	switch (o) {
	case Order::relaxed:
		return std::memory_order_relaxed;
	case Order::seq_cst:
		return std::memory_order_seq_cst;
	default:
		return std::memory_order_release;
	}
}
constexpr std::memory_order rmw_order(Order o)
{
	switch (o) {
	case Order::relaxed:
		return std::memory_order_relaxed;
	case Order::acquire:
		return std::memory_order_acquire;
	case Order::release:
		return std::memory_order_release;
	case Order::acq_rel:
		return std::memory_order_acq_rel;
	case Order::seq_cst:
		return std::memory_order_seq_cst;
	}
	return std::memory_order_seq_cst;
}
constexpr int gnu_order(Order o)
{
	switch (o) {
	case Order::relaxed:
		return __ATOMIC_RELAXED;
	case Order::acquire:
		return __ATOMIC_ACQUIRE;
	case Order::release:
		return __ATOMIC_RELEASE;
	case Order::acq_rel:
		return __ATOMIC_ACQ_REL;
	case Order::seq_cst:
		return __ATOMIC_SEQ_CST;
	}
	return __ATOMIC_SEQ_CST;
}
inline std::atomic_ref<std::uint64_t> ref(const void* p)
{
	// atomic_ref<T> needs a non-const T before C++26; a load does not write.
	return std::atomic_ref<std::uint64_t>(*static_cast<std::uint64_t*>(const_cast<void*>(p)));
}
inline std::atomic_ref<std::uint32_t> ref32(const std::uint32_t* p)
{
	return std::atomic_ref<std::uint32_t>(*const_cast<std::uint32_t*>(p));
}
} // namespace detail

struct NativeWorld {
	static std::uint64_t load(const void* p, Order o)
	{
		return detail::ref(p).load(detail::load_order(o));
	}
	static void store(void* p, std::uint64_t v, Order o)
	{
		detail::ref(p).store(v, detail::store_order(o));
	}
	static std::uint64_t fetch_add(void* p, std::uint64_t v, Order o)
	{
		return detail::ref(p).fetch_add(v, detail::rmw_order(o));
	}
	static std::uint64_t exchange(void* p, std::uint64_t v, Order o)
	{
		return detail::ref(p).exchange(v, detail::rmw_order(o));
	}
	// One AMO on RV64 (amomaxu.d); a compare-exchange loop on x86-64 (the host's implementation
	// of one AMO, not a CasWorld use by library code: LLD-02.8 §5.2).
	static std::uint64_t fetch_max(void* p, std::uint64_t v, Order o)
	{
		// Run-time order: Clang lowers a non-constant order to a switch over the five.
		return __atomic_fetch_max(static_cast<std::uint64_t*>(p), v, detail::gnu_order(o));
	}
	static std::uint32_t load32(const std::uint32_t* p, Order o)
	{
		return detail::ref32(p).load(detail::load_order(o));
	}
	static void store32(std::uint32_t* p, std::uint32_t v, Order o)
	{
		detail::ref32(p).store(v, detail::store_order(o));
	}
	static std::uint32_t fetch_add32(std::uint32_t* p, std::uint32_t v, Order o)
	{
		return detail::ref32(p).fetch_add(v, detail::rmw_order(o));
	}
	static std::uint64_t fetch_or(void* p, std::uint64_t v, Order o)
	{
		return detail::ref(p).fetch_or(v, detail::rmw_order(o));
	}
	static std::uint64_t fetch_and(void* p, std::uint64_t v, Order o)
	{
		return detail::ref(p).fetch_and(v, detail::rmw_order(o));
	}
	static bool cas(void* p, std::uint64_t expect, std::uint64_t want, Order o)
	{
		return detail::ref(p).compare_exchange_strong(expect, want, detail::rmw_order(o),
		                                              std::memory_order_relaxed);
	}
	static bool cas32(std::uint32_t* p, std::uint32_t expect, std::uint32_t want, Order o)
	{
		return detail::ref32(p).compare_exchange_strong(expect, want, detail::rmw_order(o),
		                                                std::memory_order_relaxed);
	}
	static std::uint32_t fetch_or32(std::uint32_t* p, std::uint32_t v, Order o)
	{
		return detail::ref32(p).fetch_or(v, detail::rmw_order(o));
	}
	static std::uint32_t exchange32(std::uint32_t* p, std::uint32_t v, Order o)
	{
		return detail::ref32(p).exchange(v, detail::rmw_order(o));
	}
	static void fence(Order o)
	{
		std::atomic_thread_fence(o == Order::seq_cst ? std::memory_order_seq_cst
		                                             : detail::rmw_order(o));
	}
	static void lock(void* p)
	{
		while (exchange(p, 1, Order::acquire) != 0) {
			while (load(p, Order::relaxed) != 0) {
#if defined(__x86_64__)
				__builtin_ia32_pause();
#endif
			}
		}
	}
	static void unlock(void* p) { store(p, 0, Order::release); }
	static void signal(unsigned) {}
	[[noreturn]] static void assert_failed(const char* file, int line, const char* what)
	{
		std::fprintf(stderr, "%s:%d: assertion failed: %s\n", file, line, what);
		std::abort();
	}
	static void copy(void* to, const void* from, std::size_t n) { std::memcpy(to, from, n); }
};

static_assert(RingWorld<NativeWorld> && BitWorld<NativeWorld>);
static_assert(sizeof(Word<NativeWorld>) == 8 && std::is_standard_layout_v<Word<NativeWorld>>);

} // namespace kaos::sync
