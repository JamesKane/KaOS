// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The object lock (LLD-02.3 §7.1): a ticket spin lock in one 32-bit word, for locks that share a
// slot with other fields (the header's `lock`, a thread's, a context's). The next ticket is the
// high half, the ticket being served the low half; zero is unlocked, so a zeroed slot's lock is
// free. Waiters are served in order.
//
// Taking a ticket is one AMO, whose carry leaves the top of the word. The served half is stepped
// by its holder alone, and a wrap must not carry into the tickets, so 0xFFFF steps to 0 by
// subtraction. At most 65 535 cores may wait: one ticket each.
//
// A world with spin() runs it while it waits (the kernel answers shootdowns there).
#pragma once

#include "kaos/object/debug.hpp"
#include "kaos/object/object.hpp"
#include "kaos/sync/world.hpp"

namespace kaos::object {

template <sync::World32 W> void ticket_lock(u32* p, [[maybe_unused]] u32 rank)
{
	if constexpr (DebugWorld<W>) {
		note_lock<W>(p, rank);
	}
	if constexpr (requires { W::lock32(p); }) { // a model's, which cannot search a spin
		W::lock32(p);
		return;
	}
	const u32 mine = W::fetch_add32(p, u32{1} << 16, sync::Order::acquire) >> 16;
	while ((W::load32(p, sync::Order::acquire) & 0xFFFF) != mine) {
		if constexpr (requires { W::spin(); }) {
			W::spin();
		}
	}
}

template <sync::World32 W> void ticket_unlock(u32* p)
{
	if constexpr (DebugWorld<W>) {
		note_unlock<W>(p);
	}
	if constexpr (requires { W::unlock32(p); }) {
		W::unlock32(p);
		return;
	}
	const u32 serving = W::load32(p, sync::Order::relaxed) & 0xFFFF; // only the holder moves it
#ifndef KAOS_LOCK_FLAW_CARRY
	const u32 step = serving == 0xFFFF ? u32{0} - 0xFFFF : 1;
#else
	const u32 step = 1; // the host test's control: the wrap gives out a ticket
	(void)serving;
#endif
	W::fetch_add32(p, step, sync::Order::release);
}

// Held for a scope.
template <sync::World32 W> class TicketGuard
{
  public:
	TicketGuard(u32* p, u32 rank) : p_(p) { ticket_lock<W>(p, rank); }
	TicketGuard(const TicketGuard&) = delete;
	TicketGuard& operator=(const TicketGuard&) = delete;
	~TicketGuard() { ticket_unlock<W>(p_); }

  private:
	u32* p_;
};

} // namespace kaos::object
