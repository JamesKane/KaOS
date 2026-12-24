// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The system below libroot's sync objects (LLD-04.4), for tests on the host: its futex.
#pragma once

#include "sync/waiters.hpp"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <ctime>
#include <kaos/sync/native_world.hpp>
#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace kaos::hosttest {

inline uint64_t now_ns()
{
	return uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
}
inline uint64_t in_ms(uint64_t ms)
{
	return now_ns() + ms * 1'000'000;
}

template <root::sync::Flaws F = {}> struct HostSys : sync::NativeWorld {
	static constexpr root::sync::Flaws kFlaws = F;
	static inline std::atomic<uint64_t> calls;

	// A deadline of the host's steady clock, which is CLOCK_MONOTONIC.
	static bool wait(const uint32_t* word, uint32_t expected, uint64_t deadline)
	{
		calls.fetch_add(1, std::memory_order_relaxed);
		const timespec until{.tv_sec = time_t(deadline / 1'000'000'000),
		                     .tv_nsec = long(deadline % 1'000'000'000)};
		const long r = syscall(SYS_futex, word, FUTEX_WAIT_BITSET_PRIVATE, expected,
		                       deadline == 0 ? nullptr : &until, nullptr, FUTEX_BITSET_MATCH_ANY);
		return r == 0 || errno != ETIMEDOUT;
	}
	static void wake(const uint32_t* word, uint32_t count)
	{
		calls.fetch_add(1, std::memory_order_relaxed);
		syscall(SYS_futex, word, FUTEX_WAKE_PRIVATE, count);
	}
	static void enter() {}
	static void leave() {}
	static void blocked(root::sync::Blocked*) {}
};

} // namespace kaos::hosttest
