// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The support page's changing words (LLD-02.1 §4.9, K.60): one writer, any number of readers that
// never block it. seq is odd while the writer is inside; the readers are kaos/abi/support.h's.
#pragma once

#include <kaos/abi/support.h>
#include <kaos/sync/world.hpp>

namespace kaos::core {

// `fields` stores the words, relaxed.
template <class W, class Fields> void seq_write(uint64_t& seq, Fields&& fields)
{
	using sync::Order;
	const uint64_t s = W::load(&seq, Order::relaxed); // no one else writes it
	W::store(&seq, s + 1, Order::relaxed);
	W::fence(Order::release); // the odd value before any field
	fields();
	W::store(&seq, s + 2, Order::release); // every field before the even value
}

// `core`'s own entry, on that core, at each switch to a thread and going idle.
template <class W> void publish_load(kaos_core_load& l, uint64_t now, bool running)
{
	using sync::Order;
	seq_write<W>(l.seq, [&] {
		const bool ran = W::load(&l.running, Order::relaxed) != 0;
		const uint64_t since = W::load(&l.since_ns, Order::relaxed);
		const uint64_t busy = W::load(&l.busy_ns, Order::relaxed) + (ran ? now - since : 0);
		W::store(&l.busy_ns, busy, Order::relaxed);
		W::store(&l.since_ns, now, Order::relaxed);
		W::store(&l.running, running ? 1 : 0, Order::relaxed);
	});
}

// The memory words, on core 0.
template <class W>
void publish_memory(kaos_support_page& p, uint64_t total, uint64_t free, uint64_t now)
{
	using sync::Order;
	seq_write<W>(p.mem_seq, [&] {
		W::store(&p.frames_total, total, Order::relaxed);
		W::store(&p.frames_free, free, Order::relaxed);
		W::store(&p.frames_counted_ns, now, Order::relaxed);
	});
}

// UTC at `ticks`; its writers take turns.
template <class W>
void publish_utc(kaos_support_page& p, uint64_t seconds, uint64_t nanoseconds, uint64_t ticks)
{
	using sync::Order;
	seq_write<W>(p.utc_seq, [&] {
		W::store(&p.utc_seconds, seconds, Order::relaxed);
		W::store(&p.utc_nanoseconds, nanoseconds, Order::relaxed);
		W::store(&p.utc_ticks_at, ticks, Order::relaxed);
	});
}

} // namespace kaos::core
