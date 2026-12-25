// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "interrupt.hpp"

#include "signal.hpp"

namespace kaos::root {

namespace {

constinit Lock g_lock;
constinit Interrupt* g_first = nullptr;

} // namespace

Interrupt::Interrupt(By by) : by_(by)
{
	const Seen now = event_now();
	handled_ = now.handled;
	firm_ = now.firm;
}

bool Interrupt::ran() const
{
	const Seen now = event_now();
	return by_ == By::Handler ? now.handled != handled_
	                          : by_ == By::FirmHandler && now.firm != firm_;
}

void Interrupt::link(uint32_t* word)
{
	word_ = word;
	next_ = g_first;
	g_first = this;
	this_note().interrupt = this;
}

void Interrupt::tell()
{
	if (signal_ != 0) {
		(void)call(KAOS_SYS_SIGNAL_RAISE, signal_, 1);
	} else if (sync::Sys::cas32(word_, sync::kWaiting, sync::kInterrupted, sync::Order::acq_rel)) {
		sync::Sys::wake(word_, 1);
	}
}

void Interrupt::begin(uint32_t* word)
{
	if (by_ == By::Nothing) {
		return;
	}
	const Hold l(g_lock);
	link(word);
	if (ran()) {
		tell();
	}
}

void Interrupt::begin_signal(uint64_t signal)
{
	if (by_ == By::Nothing) {
		return;
	}
	const Hold l(g_lock);
	signal_ = signal;
	link(nullptr);
	if (ran()) {
		tell();
	}
}

void Interrupt::begin_shared(uint32_t* count)
{
	if (by_ == By::Nothing) {
		return;
	}
	const Hold l(g_lock);
	shared_ = true;
	link(count);
}

void Interrupt::unlink()
{
	for (Interrupt** at = &g_first; *at != nullptr; at = &(*at)->next_) {
		if (*at == this) {
			*at = next_;
			break;
		}
	}
}

void Interrupt::end()
{
	if (by_ == By::Nothing) {
		return;
	}
	const Hold l(g_lock);
	unlink();
	this_note().interrupt = nullptr;
}

bool Interrupt::over()
{
	if (!ran()) {
		return false;
	}
	__atomic_store_n(&seen_, true, __ATOMIC_RELEASE);
	return true;
}

void Interrupt::forget(Interrupt* one)
{
	const Hold l(g_lock);
	one->unlink();
}

void Interrupt::wake_all()
{
#ifndef KAOS_ROOT_FLAW_FORGETFUL
	// A sleeper on a shared count may have looked before the handler was counted, and sleep after
	// the wake: hence the rounds, of which more than one is rare. They end though it is suspended.
	for (int round = 0; round < 100; round++) {
		{
			const Hold l(g_lock);
			bool again = false;
			for (Interrupt* i = g_first; i != nullptr; i = i->next_) {
				if (!i->ran()) {
					continue;
				}
				if (!i->shared_) {
					i->tell();
				} else if (!__atomic_load_n(&i->seen_, __ATOMIC_ACQUIRE)) {
					sync::Sys::wake(i->word_, 0);
					again = true;
				}
			}
			if (!again) {
				return;
			}
		}
		sleep_until(monotonic_ns() + 100'000);
	}
#endif
}

} // namespace kaos::root
