// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// pthread_once and call_once (LLD-10.1 §4.2).
#ifndef KAOS_LAYER_CALLONCE_H
#define KAOS_LAYER_CALLONCE_H

#include "futex_utils.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

using CallOnceFlag = Futex;

namespace callonce_impl {

enum : FutexWordType {
	kNew = 0,
	kRunning = 1,
	kRunningWaited = 2,
	kDone = 3,
};

// Acquire: the caller goes on to read what the function wrote.
inline bool callonce_fastpath(CallOnceFlag* flag)
{
	return flag->load(cpp::MemoryOrder::ACQUIRE) == kDone;
}

template <class Callback>
[[gnu::noinline, gnu::cold]] int callonce_slowpath(CallOnceFlag* flag, Callback callback)
{
	FutexWordType seen = kNew;
	if (flag->compare_exchange_strong(seen, kRunning, cpp::MemoryOrder::ACQUIRE,
	                                  cpp::MemoryOrder::ACQUIRE)) {
		callback();
		if (flag->exchange(kDone, cpp::MemoryOrder::RELEASE) == kRunningWaited) {
			flag->notify_all();
		}
		return 0;
	}
	while (seen != kDone) {
		if (seen == kRunningWaited ||
		    flag->compare_exchange_strong(seen, kRunningWaited, cpp::MemoryOrder::RELAXED,
		                                  cpp::MemoryOrder::ACQUIRE)) {
			flag->wait(kRunningWaited);
			seen = flag->load(cpp::MemoryOrder::ACQUIRE);
		}
	}
	return 0;
}

} // namespace callonce_impl
} // namespace LIBC_NAMESPACE_DECL

#endif // KAOS_LAYER_CALLONCE_H
