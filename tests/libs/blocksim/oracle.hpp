// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-12.5 §4.4: what the record of a run promises about the state after a cut. It knows nothing
// of KFS, so that `sim.oracle` can ask it about a file system that is wrong in known ways.
#pragma once

#include "blocksim.hpp"

#include <algorithm>

namespace kaos::test {

struct Promise {
	std::map<u64, u64> closed; // the transaction; how many operations it and those before have
	u64 synced = 0;            // the operations that a sync has returned for

	static u64 closed_mark(u64 txn, u64 ops) { return u64{1} << 56 | txn << 28 | ops; }
	static u64 synced_mark(u64 ops) { return u64{2} << 56 | ops; }

	static Promise before(const std::vector<Event>& events, std::size_t cut)
	{
		Promise p;
		for (std::size_t i = 0; i < cut; i++) {
			if (events[i].kind == Event::Mark) {
				const u64 m = events[i].mark;
				if (m >> 56 == 1) {
					p.closed[(m >> 28) & 0xFFFFFFF] = m & 0xFFFFFFF;
				} else {
					p.synced = std::max(p.synced, m & 0xFFFFFFF);
				}
			}
		}
		return p;
	}
	// The operations of a volume that was mounted as transaction `txn`, of `done` that there
	// were. The text says what is wrong with that; empty: nothing.
	std::string judge(u64 txn, u64 done, u64& ops) const
	{
		for (const auto& [t, n] : closed) {
			if (t <= txn) {
				ops = n;
			}
		}
		if (ops < synced) {
			return "a sync had returned for " + std::to_string(synced) +
			       " operations; the volume has " + std::to_string(ops);
		}
		if (ops > done) {
			return "the volume has operations that were never done";
		}
		return {};
	}
};

} // namespace kaos::test
