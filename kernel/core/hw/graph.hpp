// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the hardware objects share (LLD-02.6 §3.7), under G, the hardware graph's lock (§7): the
// list of the devices that nothing confines, and the frames that dead drivers left them. G is taken
// before any object's lock and never after one.
#pragma once

#include "slots.hpp"

#include <kaos/hwlife/quarantine.hpp>
#include <kaos/object/lock.hpp>

namespace kaos::core::hw {

inline constexpr uint32_t kDirectMax = 256, kQuarantineMax = 64;
inline constexpr Idx kDirectTaken = ~Idx{0}; // for a stream that is being made

struct GraphState {
	uint32_t lock = 0;
	Idx direct[kDirectMax]{}; // streams; 0: free
	hwlife::QRecord records[kQuarantineMax]{};
	hwlife::Ledger ledger{};
};

template <class W> struct Graph {
	static inline constinit GraphState state{};

	static void reset()
	{
		state = {};
		state.ledger.records = state.records;
	}
	static hwlife::Ledger& ledger() { return state.ledger; }
	static uint64_t lost_pages() { return W::load(&state.ledger.lost_pages, sync::Order::relaxed); }
};

// The world of lib/hwlife's quarantine.
template <class W> struct GraphWorld : W {
	static void lock_graph() { obj::ticket_lock<W>(&Graph<W>::state.lock, obj::kRankGraph); }
	static void unlock_graph() { obj::ticket_unlock<W>(&Graph<W>::state.lock); }
};

} // namespace kaos::core::hw
