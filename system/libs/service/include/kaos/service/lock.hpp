// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A lock over addr_wait for the system's servers and the libraries that `init` shares with them:
// it needs no libroot. The kernel does not lend priority through it: hold it for moments only.
#pragma once

#include <kaos/abi/calls.h>
#include <kaos/abi/syscall.h>

namespace kaos::service {

class Lock
{
  public:
	constexpr Lock() = default;
	Lock(const Lock&) = delete;
	Lock& operator=(const Lock&) = delete;

	bool try_acquire()
	{
		uint32_t seen = 0;
		return __atomic_compare_exchange_n(&word_, &seen, 1u, false, __ATOMIC_ACQUIRE,
		                                   __ATOMIC_RELAXED);
	}
	void acquire()
	{
		if (try_acquire()) {
			return;
		}
		while (__atomic_exchange_n(&word_, 2u, __ATOMIC_ACQUIRE) != 0) {
			(void)kaos_syscall(KAOS_SYS_ADDR_WAIT, reinterpret_cast<uint64_t>(&word_), 2, 0, 0, 0,
			                   0);
		}
	}
	void release()
	{
		if (__atomic_exchange_n(&word_, 0u, __ATOMIC_RELEASE) == 2) {
			(void)kaos_syscall(KAOS_SYS_ADDR_WAKE, reinterpret_cast<uint64_t>(&word_), 1, 0, 0, 0,
			                   0);
		}
	}

  private:
	uint32_t word_ = 0; // 0 free, 1 taken, 2 taken and perhaps waited for
};

class Hold
{
  public:
	explicit Hold(Lock& lock) : lock_(lock) { lock_.acquire(); }
	~Hold() { lock_.release(); }
	Hold(const Hold&) = delete;
	Hold& operator=(const Hold&) = delete;

  private:
	Lock& lock_;
};

} // namespace kaos::service
