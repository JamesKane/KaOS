// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-12.5 §4.4: the oracle. A workload runs once on a recording disk; then, for every state
// that a power cut may leave, the volume must mount, be the model after as many operations as
// its transaction has, not be older than a sync that returned, pass kfs_check, and still be
// right after something was written to it.
#pragma once

#include "workload.hpp"

namespace kaos::test {

struct CrashOptions {
	u64 seed = 1;
	CutOptions cuts;
	bool lying = false;    // the disk says FLUSH is done and does nothing (§4.5)
	bool in_order = false; // completions in the order of submission
	unsigned depth = 32;
	u64 stride = 1;    // only every n-th state is looked at
	bool worn = false; // after the first sync some places that come next take no write
};

struct CrashResult {
	u64 states = 0, refused = 0;
	std::string failure; // empty: every state was right
};

inline std::vector<u8> fresh_volume(u64 units, const kfs::FormatOptions& format = {})
{
	BlockSim disk({.units = units, .seed = 7});
	Fs fs(disk);
	if (!fs.format(format).done()) {
		return {};
	}
	return disk.image();
}

inline std::string check_text(const kfs::CheckReport& r)
{
	std::string all;
	for (const std::string& p : r.problems) {
		all += "\n    " + p;
	}
	return all;
}

inline CrashResult crash_check(const std::vector<u8>& base, const std::vector<Do>& workload,
                               const CrashOptions& options)
{
	CrashResult result;
	BlockSim sim({.units = base.size() / 512,
	              .seed = options.seed,
	              .depth = options.depth,
	              .in_order = options.in_order},
	             base);
	sim.lie_about_flush(options.lying);
	Fs fs(sim);
	if (!fs.mount().done()) {
		result.failure = "the fresh volume does not mount";
		return result;
	}
	Runner run(fs, &sim);
	bool worn = options.worn;
	for (const Do& d : workload) {
		if (!run.apply(d)) {
			result.failure = "the workload itself: " + run.wrong;
			return result;
		}
		if (worn && d.kind == Do::Sync) { // from now on, so that there is something to lose
			worn = false;
			for (const auto& [at, blocks] : fs.engine.tree_free().runs()) {
				for (const u64 far : {u64{2}, 7 + options.seed % 5, u64{20}}) {
					if (blocks > 64) {
						sim.spoil((at + far) * 8, 8);
					}
				}
			}
		}
	}
	if (!fs.commit().done()) {
		result.failure = "the last commit failed";
		return result;
	}
	sim.mark(u64{2} << 56 | run.done);
	if (options.worn && fs.events.lines.empty()) {
		result.failure = "no write met a worn place";
		return result;
	}

	CutOptions cuts = options.cuts;
	cuts.seed = options.seed;
	const u64 bytes = base.size();
	if (!cuts.tear_too) {
		cuts.tear_too = [bytes](const Event& e) {
			for (unsigned slot = 0; slot < 4; slot++) {
				if (e.first * 512 == kfs::slot_place(bytes, slot)) {
					return true;
				}
			}
			return false;
		};
	}
	const std::vector<Event>& events = sim.run().events;
	const u64 first_txn = fs.engine.mounted_txn();
	u64 seen = 0;
	for_each_state(base, sim.run(), cuts, [&](const DiskState& state) {
		if (seen++ % options.stride != options.seed % options.stride) {
			return true;
		}
		result.states++;
		const auto fail = [&](const std::string& what) {
			result.failure = what + "\n  cut before event " + std::to_string(state.cut) + " of " +
			                 std::to_string(events.size()) + ", loose writes there: [" +
			                 state.choice + "], seed " + std::to_string(options.seed) +
			                 "\n  workload:";
			for (const Do& d : workload) {
				result.failure += "\n    " + d.text() + ",";
			}
			return false;
		};
		// What the record says before the cut.
		std::map<u64, u64> closed;
		u64 synced = 0;
		for (std::size_t i = 0; i < state.cut; i++) {
			if (events[i].kind == Event::Mark) {
				const u64 m = events[i].mark;
				if (m >> 56 == 1) {
					closed[(m >> 28) & 0xFFFFFFF] = m & 0xFFFFFFF;
				} else {
					synced = std::max(synced, m & 0xFFFFFFF);
				}
			}
		}
		StateDisk disk(state);
		u64 ops = 0;
		{
			Fs after(disk);
			const kfs::Step s = after.mount();
			if (!s.done()) {
				if (options.lying && s.error == Error::Io) {
					result.refused++; // refused with a message: allowed when the disk lied
					return true;
				}
				return fail(std::string("it does not mount: ") + kfs::error_name(s.error));
			}
			const u64 txn = after.engine.mounted_txn();
			if (txn < first_txn && !options.lying) {
				return fail("it went back behind the mounted volume");
			}
			for (const auto& [t, n] : closed) {
				if (t <= txn) {
					ops = n;
				}
			}
			if (!options.lying && ops < synced) {
				return fail("a sync had returned for " + std::to_string(synced) +
				            " operations; the volume has " + std::to_string(ops));
			}
			if (ops >= run.after.size()) {
				return fail("the volume has operations that were never done");
			}
			if (const auto diff = differ(after, run.after[ops], options.lying)) {
				return fail("transaction " + std::to_string(txn) + " is not the state after " +
				            std::to_string(ops) + " operations: " + *diff);
			}
			// Step 6: a volume that looks good and has its free space wrong shows itself now.
			u64 ino = 0;
			if (!after.settle().done() ||
			    !after.create(1, "after the cut", kfs::kModeFile | 0644, ino).done() ||
			    !after.write(ino, 0, filler(9000, state.cut)).done() || !after.unmount().done()) {
				return fail("it cannot be written to after the cut");
			}
			for (const std::string& line : after.events.lines) {
				if (!options.lying) {
					return fail("the log says: " + line);
				}
			}
		}
		const kfs::CheckReport report =
		    check_disk([&](u64 unit, u32 units, u8* to) { disk.read(unit, units, to); }, bytes,
			           !options.lying);
		if (!report.ok()) {
			return fail("kfs_check after the cut and a write:" + check_text(report));
		}
		Fs again(disk);
		if (!again.mount().done()) {
			return fail("it does not mount the second time");
		}
		Model want = run.after[ops];
		u64 ino = 0;
		TestClock clock;
		want.create(1, "after the cut", kfs::kModeFile | 0644, "", clock.time, ino);
		want.write(ino, 0, filler(9000, state.cut), clock.time);
		if (const auto diff = differ(again, want, options.lying)) {
			return fail("after the cut and a write: " + *diff);
		}
		return true;
	});
	return result;
}

} // namespace kaos::test
