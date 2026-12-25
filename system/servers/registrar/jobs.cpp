// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "jobs.hpp"

namespace kaos::registrar {

namespace {
constexpr size_t kJobsMax = 256;
}

void Jobs::put(Job&& job)
{
	size_t waiting = 0;
	{
		const Hold hold(lock_);
		waiting = jobs_.size();
	}
	if (waiting >= kJobsMax) { // a few more, if several come at once, do no harm
		BMessage reply(B_REPLY);
		job.reply(reply, B_BUSY);
		return;
	}
	{
		const Hold hold(lock_);
		jobs_.push_back(std::move(job));
	}
	(void)__atomic_fetch_add(&turn_, 1, __ATOMIC_RELEASE);
	(void)kcall(KAOS_SYS_ADDR_WAKE, reinterpret_cast<uint64_t>(&turn_), 1);
}

Job Jobs::take()
{
	for (;;) {
		const uint32_t seen = __atomic_load_n(&turn_, __ATOMIC_ACQUIRE);
		{
			const Hold hold(lock_);
			if (!jobs_.empty()) {
				Job job = std::move(jobs_.front());
				jobs_.pop_front();
				return job;
			}
		}
		(void)kcall(KAOS_SYS_ADDR_WAIT, reinterpret_cast<uint64_t>(&turn_), seen, 0);
	}
}

} // namespace kaos::registrar
