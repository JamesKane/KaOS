// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/driver/line_thread.hpp>

namespace kaos::driver {

using service::kcall;

Status LineThread::start()
{
	orders_ = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	answers_ = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	if (orders_ == 0 || answers_ == 0 || !loop.good()) {
		return Status::NoMemory;
	}
	const Status s = loop.on_signal(orders_, kOrder, [this](uint64_t) {
		if (__atomic_load_n(&given_, __ATOMIC_ACQUIRE) == done_) {
			return;
		}
		Call<> f = f_;
		f();
		__atomic_store_n(&done_, done_ + 1, __ATOMIC_RELEASE);
		(void)kcall(KAOS_SYS_SIGNAL_RAISE, answers_, kDone);
	});
	if (s != Status::Ok) {
		return s;
	}
	runs_ = service::spawn([](uint64_t me) { reinterpret_cast<LineThread*>(me)->body(); },
	                       reinterpret_cast<uint64_t>(this), kLinePriority, "line");
	return runs_ ? Status::Ok : Status::NoMemory;
}

void LineThread::body()
{
	loop.run();
	(void)kcall(KAOS_SYS_SIGNAL_RAISE, answers_, kOver);
}

void LineThread::order(Call<> f)
{
	if (!runs_) { // not yet, or no more: then this thread is the only one
		return f();
	}
	f_ = f;
	const uint32_t n = given_ + 1;
	__atomic_store_n(&given_, n, __ATOMIC_RELEASE);
	(void)kcall(KAOS_SYS_SIGNAL_RAISE, orders_, kOrder);
	while (__atomic_load_n(&done_, __ATOMIC_ACQUIRE) != n) {
		(void)kcall(KAOS_SYS_SIGNAL_WAIT, answers_, kDone, 0);
	}
}

void LineThread::stop()
{
	if (runs_) {
		order([this] { loop.stop(); });
		(void)kcall(KAOS_SYS_SIGNAL_WAIT, answers_, kOver, 0);
		runs_ = false;
	}
}

} // namespace kaos::driver
