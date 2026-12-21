// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// kstd::cas, the only compare-exchange in kernel/ and lib/ (LLD-01.3 §4.2 rules A-4, A-5;
// HLD-02-D4: allowed only where a design names it). With Zacas it compiles to amocas; without,
// to Clang's constrained LR/SC loop. It is never inlined, so check-atomics finds every LR/SC
// loop in the image inside a kstd::cas symbol (tools/atomics-allow.txt) and audits it there.
#pragma once

#include <atomic>
#include <cstdint>
#include <type_traits>

namespace kstd {

// Strong compare-exchange: true and `a` = desired if `a` held `expected`; else false and
// `expected` = what `a` held. The failure order is the success order's load half.
template <class T>
[[gnu::noinline]] bool cas(std::atomic<T>& a, T& expected, T desired, std::memory_order o)
{
	static_assert(std::is_same_v<T, std::uint32_t> || std::is_same_v<T, std::uint64_t>,
	              "kstd::cas is 32- or 64-bit only (rule A-1)");
	switch (o) {
	case std::memory_order_relaxed:
		return a.compare_exchange_strong(expected, desired, std::memory_order_relaxed,
		                                 std::memory_order_relaxed);
	case std::memory_order_release:
		return a.compare_exchange_strong(expected, desired, std::memory_order_release,
		                                 std::memory_order_relaxed);
	case std::memory_order_acq_rel:
		return a.compare_exchange_strong(expected, desired, std::memory_order_acq_rel,
		                                 std::memory_order_acquire);
	// NOLINTNEXTLINE(custom-kaos-atomic-explicit-order): kept correct, though A-2 forbids asking
	case std::memory_order_seq_cst:
		// NOLINTNEXTLINE(custom-kaos-atomic-explicit-order)
		return a.compare_exchange_strong(expected, desired, std::memory_order_seq_cst,
		                                 std::memory_order_seq_cst);
	default: // acquire, and consume, which is acquire
		return a.compare_exchange_strong(expected, desired, std::memory_order_acquire,
		                                 std::memory_order_acquire);
	}
}

} // namespace kstd
