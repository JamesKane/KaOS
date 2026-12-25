// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "asleep.hpp"

#include "../thread/thread.hpp"

#include <stdlib.h>

namespace kaos::root {

Asleep::Asleep(OpenFile* const* files, uint32_t count, void* block, Interrupt::By by)
    : files_(files), file_count_(count), block_(block), interrupt_(by)
{
	sync::Blocked::undo = &Asleep::undo;
}

// The thread's set, which watches a signal of its own for good: a handler raises it.
bool Asleep::ready()
{
	Thread* const t = self();
	if (t->poll_set == 0) {
		const kaos_handle_t signal = call(KAOS_SYS_SIGNAL_CREATE).r1;
		const kaos_handle_t set = signal != 0 ? call(KAOS_SYS_WAITSET_CREATE).r1 : 0;
		if (set == 0 || call(KAOS_SYS_WAITSET_WATCH, set, signal, 1, 0).status != KAOS_OK) {
			(void)call(KAOS_SYS_CAP_CLOSE, set);
			(void)call(KAOS_SYS_CAP_CLOSE, signal);
			return false;
		}
		t->poll_signal = signal;
		t->poll_set = set;
	}
	set_ = t->poll_set;
	signal_ = t->poll_signal;
	return true;
}

void Asleep::clear(const Source& s)
{
	if (s.is_signal) { // nobody else takes it: watchers have a copy of each raise
		(void)call(KAOS_SYS_SIGNAL_WAIT, s.handle, s.bits, 1 /* no wait */);
	}
}

bool Asleep::watch(const Source& s)
{
	const bool ok = call(KAOS_SYS_WAITSET_WATCH, set_, s.handle, s.bits, 1).status == KAOS_OK;
	watched_ += ok;
#ifdef KAOS_ROOT_FLAW_LIMIT_SHOWN
	refused = refused || !ok;
#endif
	return ok;
}

void Asleep::unwatch(const Source& s)
{
	(void)call(KAOS_SYS_WAITSET_WATCH, set_, s.handle, 0, 0);
}

void Asleep::sleep(uint64_t deadline)
{
	kaos_wait_event events[8];
	__atomic_store_n(&this_note().blocked, this, __ATOMIC_RELEASE);
	if (set_ != 0) {
		interrupt_.begin_signal(signal_);
	}
	leave_critical();
	const uint64_t until = deadline == kNoDeadline ? kForever : deadline;
	if (set_ == 0) {
		sleep_until(until);
	} else {
		(void)call(KAOS_SYS_WAITSET_WAIT, set_, to_word(events), 8, until);
	}
	enter_critical();
	if (set_ != 0) {
		interrupt_.end();
	}
	__atomic_store_n(&this_note().blocked, nullptr, __ATOMIC_RELEASE);
}

// The thread was killed in sleep(), and its stack is still there.
void Asleep::undo(sync::Blocked* self)
{
	auto* const a = static_cast<Asleep*>(self);
	for (uint32_t i = 0; i < a->watched_; i++) {
		a->unwatch(a->sources_[i]);
	}
#ifdef KAOS_ROOT_FLAW_FILES_KEPT
	constexpr bool kGive = false;
#else
	constexpr bool kGive = true;
#endif
	for (uint32_t i = 0; i < a->file_count_; i++) {
		if (kGive && a->files_[i] != nullptr) {
			(void)release(a->files_[i]);
		}
	}
	free(a->block_);
}

} // namespace kaos::root
