// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Which signals wait, and for whom (LLD-10.2 §4.2, §8 `sig.pending`), against a model.
#include "signal/pending.hpp"

#include <algorithm>
#include <kaos/ktest/ktest.hpp>
#include <random>
#include <set>
#include <thread>
#include <vector>

using kaos::root::bit_of;
using kaos::root::kAllSignals;
using kaos::root::Pending;

namespace {

uint64_t bits_of(const std::set<int>& s)
{
	uint64_t b = 0;
	for (const int n : s) {
		b |= bit_of(n);
	}
	return b;
}

} // namespace

KTEST_CASE(signals, pending)
{
	std::mt19937 rng(unsigned(kt_.seed + 1));
	Pending p;
	std::set<int> waits;
	std::vector<uint64_t> masks{0};
	REQUIRE(p.add_thread(0) == kAllSignals);
	const auto taken = [&](int n) {
		return std::any_of(masks.begin(), masks.end(),
		                   [n](uint64_t m) { return (m & bit_of(n)) == 0; });
	};
	for (int step = 0; step < 200'000; step++) {
		std::set<int> closed;
		for (int n = 1; n < 32; n++) {
			if (!taken(n)) {
				closed.insert(n);
			}
		}
		// What somebody takes from now on, and nobody did.
		const auto opened = [&] {
			uint64_t b = 0;
			for (const int n : closed) {
				b |= taken(n) ? bit_of(n) : 0;
			}
			return b;
		};
		// Mostly blocked, or no signal would ever wait.
		const uint64_t mask = (rng() | rng() | (rng() & rng())) & kAllSignals;
		switch (rng() % 8) {
		case 0:
			if (masks.size() < 6) {
				masks.push_back(mask);
				REQUIRE(p.add_thread(mask) == opened());
			}
			break;
		case 1:
			if (masks.size() > 1) {
				p.remove_thread(masks.back());
				masks.pop_back();
			}
			break;
		case 2:
		case 3: {
			uint64_t& m = masks[rng() % masks.size()];
			const uint64_t was = m;
			m = mask;
			REQUIRE(p.change(was, mask) == opened());
			break;
		}
		case 4: { // sigwait
			const uint64_t want = mask & rng();
			uint64_t got = 0;
			for (int n = 1; n < 32; n++) {
				if ((want & bit_of(n)) != 0 && waits.erase(n) != 0) {
					got |= bit_of(n);
				}
			}
			REQUIRE(p.take(want) == got);
			break;
		}
		case 5: { // the signal thread's turn: the lowest that somebody takes
			const auto first = std::find_if(waits.begin(), waits.end(), taken);
			const int want = first == waits.end() ? 0 : *first;
			waits.erase(want);
			REQUIRE(p.next() == want);
			break;
		}
		default: {
			const int n = 1 + int(rng() % 31);
			waits.insert(n);
			p.post(bit_of(n));
			break;
		}
		}
		REQUIRE(p.bits() == bits_of(waits));
	}
}

// Each signal that was posted is delivered once: the last opener or the poster sees it.
KTEST_CASE(signals, opened_while_sent)
{
	for (int round = 0; round < 2000; round++) {
		Pending p;
		(void)p.add_thread(kAllSignals);
		int by_sender = 0, by_opener = 0;
		std::thread sender([&] {
			p.post(bit_of(5));
			by_sender = p.next();
		});
		if ((p.change(kAllSignals, 0) & p.bits()) != 0) {
			by_opener = p.next();
		}
		sender.join();
		REQUIRE(by_sender + by_opener == 5);
		REQUIRE(p.bits() == uint64_t{0});
	}
}
