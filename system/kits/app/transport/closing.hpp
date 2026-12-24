// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// How a receiver takes a silent connection back while its sender may be putting something in
// (LLD-04.2 §4.9): each message is taken exactly once. W is the hardware; the model runs this code.
#pragma once

#include "wire.hpp"

#include <kaos/sync/order.hpp>

namespace BPrivate {

struct ClosingFlaws {
	bool no_fence = false; // the receiver looks without a fence
	bool no_look = false;  // the sender does not look how far the receiver got
};

// The receiver's: nothing is owed, the ring looked empty. True: it is closed, and `head` is final.
template <class W, ClosingFlaws F = {}>
bool take_back(std::byte* state, const std::byte* tail, uint64 head)
{
	using Order = kaos::sync::Order;
	W::store(state, kClosing, Order::relaxed);
	if (!F.no_fence) {
		// Pairs with the fence that ends publish(): either this side sees the new tail, or the
		// sender sees the state.
		W::fence(Order::seq_cst);
	}
	const bool empty = W::load(tail, Order::acquire) == head;
	// Release: who sees that it is closed sees the last head.
	W::store(state, empty ? kClosed : kOpen, Order::release);
	return empty;
}

enum class Fate : uint8 { taken, undecided, again, gone };

// The sender's, after publish(), which ends with a full fence. `mine`: the tail that has the slot.
template <class W, ClosingFlaws F = {}>
Fate fate_of(const std::byte* state, const std::byte* head, uint64 mine)
{
	using Order = kaos::sync::Order;
	switch (W::load(state, Order::acquire)) {
	case kOpen:
		return Fate::taken; // or it will be
	case kClosing:
		return Fate::undecided;
	case kClosed:
		return !F.no_look && int64(W::load(head, Order::acquire) - mine) >= 0 ? Fate::taken
		                                                                      : Fate::again;
	default:
		return Fate::gone;
	}
}

} // namespace BPrivate
