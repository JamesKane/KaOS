// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The world concepts (LLD-02.8 §5.1): what a lib/ algorithm may do to shared memory. A world
// is a type with static functions only, never an object, so the kernel's instantiation costs
// nothing and the model checker's can take every operation.
#pragma once

#include "kaos/sync/order.hpp"

#include <concepts>
#include <cstddef>
#include <cstdint>

namespace kaos::sync {

template <class W>
concept World = requires(void* p, const void* cp, std::uint64_t v, Order o, unsigned n,
                         const char* s, int line) {
	{ W::load(cp, o) } -> std::same_as<std::uint64_t>;
	{ W::store(p, v, o) } -> std::same_as<void>;
	{ W::fetch_add(p, v, o) } -> std::same_as<std::uint64_t>; // wrapping; returns the old value
	{ W::exchange(p, v, o) } -> std::same_as<std::uint64_t>;
	{ W::fetch_max(p, v, o) } -> std::same_as<std::uint64_t>; // unsigned (amomaxu.d)
	{ W::fence(o) } -> std::same_as<void>;  // acquire, release, acq_rel or seq_cst
	{ W::lock(p) } -> std::same_as<void>;   // acquire
	{ W::unlock(p) } -> std::same_as<void>; // release
	{ W::signal(n) } -> std::same_as<void>; // wake sleepers on doorbell n
	{ W::assert_failed(s, line, s) } -> std::same_as<void>;
};

// Rings add bulk copies of slot bytes (Ath-02: slot bytes are plain copies).
template <class W>
concept RingWorld = World<W> && requires(void* to, const void* from, std::size_t n) {
	{ W::copy(to, from, n) } -> std::same_as<void>;
};

// 32-bit words, for the counts packed into layouts with other fields (LLD-02.3 §5.1: an object
// header's `refs` and `owner`). A location is accessed at one width only.
template <class W>
concept World32 =
    World<W> && requires(std::uint32_t* p, const std::uint32_t* cp, std::uint32_t v, Order o) {
	    { W::load32(cp, o) } -> std::same_as<std::uint32_t>;
	    { W::store32(p, v, o) } -> std::same_as<void>;
	    { W::fetch_add32(p, v, o) } -> std::same_as<std::uint32_t>; // wrapping; one AMO (amoadd.w)
    };

// Bit sets and the one conditional write (LLD-01.4 §4.6, LLD-01.5 §4.6): masks of cores and of
// IPI kinds, and the ASID fast path's compare-and-swap, which may be the kernel's only LR/SC
// (LLD-01.3 A-4).
template <class W>
concept BitWorld =
    World32<W> && requires(void* p, std::uint32_t* q, std::uint64_t v, std::uint32_t w, Order o) {
	    { W::fetch_or(p, v, o) } -> std::same_as<std::uint64_t>;
	    { W::fetch_and(p, v, o) } -> std::same_as<std::uint64_t>;
	    { W::cas(p, v, v, o) } -> std::same_as<bool>; // expected, wanted; true if it wrote
	    { W::fetch_or32(q, w, o) } -> std::same_as<std::uint32_t>;
	    { W::exchange32(q, w, o) } -> std::same_as<std::uint32_t>;
    };

// A shared 64-bit word, so library code reads naturally and every access names its order.
// Standard layout, one uint64_t: ABI-visible layouts may hold it.
template <class W> struct Word {
	alignas(8) std::uint64_t raw;
	std::uint64_t load(Order o) const { return W::load(&raw, o); }
	void store(std::uint64_t v, Order o) { W::store(&raw, v, o); }
	std::uint64_t fetch_add(std::uint64_t v, Order o) { return W::fetch_add(&raw, v, o); }
	std::uint64_t exchange(std::uint64_t v, Order o) { return W::exchange(&raw, v, o); }
	std::uint64_t fetch_max(std::uint64_t v, Order o) { return W::fetch_max(&raw, v, o); }
};

} // namespace kaos::sync

#define KAOS_WORLD_ASSERT(W, cond)                                                                 \
	((cond) ? static_cast<void>(0) : W::assert_failed(__FILE__, __LINE__, #cond))
