// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A signal from outside, for a child that may not listen yet (LLD-10.2 §4.3). Nothing here knows
// the kernel: the model checker runs it as it is (`sig.kill-vs-listen`).
//
// The child listens before it gives any signal a handler, and says so before it says that it does
// not ignore it any more. So the parent asks in the other order. What is ignored and what is
// blocked are one word: apart they would tell of two moments, and a signal that the child first
// blocked and then ignored could look like neither.
#pragma once

#include "../sync/benaphore.hpp"
#include "team_page.hpp"

namespace kaos::root {

inline constexpr unsigned kBlockedShift = 32; // in TeamPage::ignored

// `raise` sets the signal in the child's control signal. True: the child did not listen, and the
// signal's action was the default, which is the sender's to do.
template <class S, class Raise>
bool is_mine_to_do(const TeamPage& page, uint64_t bit, Raise&& raise)
{
	using sync::Order;
	bool listens = S::kFlaws.asks_early && S::load32(&page.listening, Order::acquire) != 0;
	raise();
	S::fence(Order::seq_cst);
	const uint64_t kept = S::load(&page.ignored, Order::acquire);
	if constexpr (!S::kFlaws.asks_early) {
		listens = S::load32(&page.listening, Order::acquire) != 0;
	}
	return !listens && (kept & (bit | bit << kBlockedShift)) == 0;
}

} // namespace kaos::root
