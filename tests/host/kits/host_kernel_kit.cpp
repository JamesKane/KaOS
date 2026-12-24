// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The calls of the Kernel Kit that the kits' tests on the host need: libroot's own algorithms
// (LLD-04.4) on the host's futex.
#include "../sync/host_sys.hpp"

#include <OS.h>
#include <thread>

namespace {

#ifdef KAOS_FLAW_STAYS_SLOW
using Sys = kaos::hosttest::HostSys<{.stays_slow = true}>;
#else
using Sys = kaos::hosttest::HostSys<>;
#endif
using Lock = kaos::root::sync::Benaphore<Sys>;

} // namespace

uint64_t host_system_calls()
{
	return Sys::calls;
}

void benaphore_init(benaphore* lock)
{
	*lock = BENAPHORE_INITIALIZER;
}
void benaphore_lock(benaphore* lock)
{
	(void)Lock::lock(lock);
}
status_t benaphore_lock_etc(benaphore* lock, uint32 flags, bigtime_t timeout)
{
	uint64_t deadline = kaos::root::sync::kNoLimit;
	if ((flags & B_RELATIVE_TIMEOUT) != 0) {
		deadline = timeout <= 0 ? kaos::root::sync::kPoll
		                        : kaos::hosttest::now_ns() + uint64_t(timeout) * 1000;
	}
	if (Lock::lock(lock, deadline)) {
		return B_OK;
	}
	return deadline == kaos::root::sync::kPoll ? B_WOULD_BLOCK : B_TIMED_OUT;
}
void benaphore_unlock(benaphore* lock)
{
	Lock::unlock(lock);
}
[[gnu::weak]] thread_id find_thread(const char*) // of the caller alone
{
	static thread_local const thread_id me = gettid();
	return me;
}
status_t snooze(bigtime_t amount)
{
	std::this_thread::sleep_for(std::chrono::microseconds(amount));
	return B_OK;
}
bigtime_t system_time()
{
	return bigtime_t(kaos::hosttest::now_ns() / 1000);
}
