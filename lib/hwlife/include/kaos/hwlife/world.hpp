// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the hardware objects' logic needs of its world (LLD-02.6 §5.4): atomics, and the lock over
// the hardware graph, G (rank 35, §7).
#pragma once

#include "kaos/sync/world.hpp"

#include <concepts>

namespace kaos::hwlife {

using sync::Order;

template <class W>
concept GraphWorld = sync::BitWorld<W> && requires {
	{ W::lock_graph() } -> std::same_as<void>;
	{ W::unlock_graph() } -> std::same_as<void>;
};

// G, for a scope. Nothing is posted, severed or freed under it.
template <GraphWorld W> class Graph
{
  public:
	Graph() { W::lock_graph(); }
	Graph(const Graph&) = delete;
	Graph& operator=(const Graph&) = delete;
	~Graph() { W::unlock_graph(); }
};

} // namespace kaos::hwlife
