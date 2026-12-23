// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLVM libc's Futex over addr_wait and addr_wake (LLD-10.1 §4.2). Its locks are built on it.
#ifndef KAOS_LAYER_FUTEX_UTILS_H
#define KAOS_LAYER_FUTEX_UTILS_H

#include "hdr/errno_macros.h"
#include "hdr/stdint_proxy.h"
#include "src/__support/CPP/atomic.h"
#include "src/__support/CPP/optional.h"
#include "src/__support/error_or.h"
#include "src/__support/macros/config.h"
#include "src/__support/time/abs_timeout.h"
#include "system.h"

namespace LIBC_NAMESPACE_DECL {

using FutexWordType = uint32_t;

class Futex : public cpp::Atomic<FutexWordType>
{
  public:
	using Timeout = internal::AbsTimeout;

	constexpr Futex(FutexWordType value) : cpp::Atomic<FutexWordType>(value) {}

	Futex& operator=(FutexWordType value)
	{
		store(value);
		return *this;
	}

	// The kernel names a word by its memory, so a word shared between teams needs nothing more.
	ErrorOr<int> wait(FutexWordType expected, cpp::optional<Timeout> timeout = cpp::nullopt,
	                  bool /*is_shared*/ = false)
	{
		int r = kaos_root_futex_wait(word(), expected, timeout ? &timeout->get_timespec() : nullptr,
		                             timeout && timeout->is_realtime());
		if (r < 0) {
			return cpp::unexpected(r);
		}
		return 0;
	}

	ErrorOr<int> notify_one(bool /*is_shared*/ = false) { return wake(1); }
	ErrorOr<int> notify_all(bool /*is_shared*/ = false) { return wake(UINT32_MAX); }

	// The kernel moves no waiter to another word. Callers take the error as "wake it instead".
	ErrorOr<int> requeue_to(Futex& /*other*/, cpp::optional<FutexWordType> /*expected*/,
	                        int /*wake_limit*/, int /*requeue_limit*/, bool /*is_shared*/ = false)
	{
		return cpp::unexpected(ENOSYS);
	}

  private:
	const uint32_t* word() const { return reinterpret_cast<const uint32_t*>(this); }

	ErrorOr<int> wake(uint32_t count)
	{
		int r = kaos_root_futex_wake(word(), count);
		if (r < 0) {
			return cpp::unexpected(r);
		}
		return r;
	}
};

static_assert(sizeof(Futex) == sizeof(FutexWordType) && __is_standard_layout(Futex));

} // namespace LIBC_NAMESPACE_DECL

#endif // KAOS_LAYER_FUTEX_UTILS_H
