// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-12.5 §4.4: the oracle. A workload runs once on a recording disk; then, for every state
// that a power cut may leave, the volume must mount, be the model after as many operations as
// its transaction has, not be older than a sync that returned, pass kfs_check, and still be
// right after something was written to it.
#pragma once

#include "oracle.hpp"
#include "workload.hpp"

#include <cstdlib>
#include <sstream>

namespace kaos::test {

struct CrashOptions {
	u64 seed = 1;
	CutOptions cuts;
	bool lying = false;    // the disk says FLUSH is done and does nothing (§4.5)
	bool in_order = false; // completions in the order of submission
	unsigned depth = 32;
	u64 stride = 1;        // only every n-th state is looked at
	std::vector<Do> start; // done and committed before anything can be lost
	u64 only = ~u64{0};    // look at this state alone
	bool worn = false;     // after the first sync some places that come next take no write
};

// A case as lines of text, and back (LLD-12.5 §4.7): what a failure prints is what is run again.
inline std::string case_text(const std::vector<Do>& workload, const CrashOptions& o)
{
	std::string all =
	    "case seed=" + std::to_string(o.seed) + " only=" + std::to_string(o.only) +
	    " lying=" + std::to_string(int(o.lying)) + " in_order=" + std::to_string(int(o.in_order)) +
	    " worn=" + std::to_string(int(o.worn)) + " cache=" + std::to_string(int(o.cuts.cache)) +
	    " depth=" + std::to_string(o.depth) + "\n";
	for (const Do& d : o.start) {
		all += "start " + d.text() + "\n";
	}
	for (const Do& d : workload) {
		all += "then " + d.text() + "\n";
	}
	return all + "end\n";
}
inline bool parse_case(const std::string& text, std::vector<Do>& workload, CrashOptions& o)
{
	std::istringstream in(text);
	std::string line;
	bool inside = false;
	workload.clear();
	o = {};
	while (std::getline(in, line)) {
		if (line.starts_with("case ")) {
			std::istringstream words(line.substr(5));
			unsigned found = 0;
			for (std::string word; words >> word; found++) {
				const std::size_t is = word.find('=');
				if (is == std::string::npos) {
					return false;
				}
				const std::string name = word.substr(0, is);
				char* behind = nullptr;
				const u64 value = std::strtoull(word.c_str() + is + 1, &behind, 10);
				if (*behind != 0 || behind == word.c_str() + is + 1) {
					return false;
				}
				if (name == "seed") {
					o.seed = value;
				} else if (name == "only") {
					o.only = value;
				} else if (name == "lying") {
					o.lying = value != 0;
				} else if (name == "in_order") {
					o.in_order = value != 0;
				} else if (name == "worn") {
					o.worn = value != 0;
				} else if (name == "cache") {
					o.cuts.cache = value != 0;
				} else if (name == "depth") {
					o.depth = unsigned(value);
				} else {
					return false;
				}
			}
			if (found != 7) {
				return false;
			}
			inside = true;
		} else if (inside && line == "end") {
			return true;
		} else if (inside) {
			const bool first = line.starts_with("start ");
			const std::optional<Do> d = Do::parse(line.substr(first ? 6 : 5));
			if (!d || (!first && !line.starts_with("then "))) {
				return false;
			}
			(first ? o.start : workload).push_back(*d);
		}
	}
	return false;
}

struct CrashResult {
	u64 states = 0, refused = 0;
	std::vector<Event> events; // the record that the states come from
	std::string failure;       // empty: every state was right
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

// The indexes that programs made, when nothing waits in the background: all of them are ready.
// What is in them is kfs_check's to compare.
inline bool same_indexes(const kfs::Engine& engine, const Model& model)
{
	std::map<std::string, u32> have;
	kfs::Engine::IndexStat stat;
	for (u64 after = 0; engine.index_stat(after, stat); after = stat.id) {
		if (stat.id >= kfs::kTreeFirstIndex + 4) {
			if (stat.state != kfs::kRootReady) {
				return false;
			}
			have[stat.name] = stat.type;
		}
	}
	return have == model.indexes;
}

inline CrashResult crash_check(const std::vector<u8>& volume, const std::vector<Do>& workload,
                               const CrashOptions& options)
{
	CrashResult result;
	std::vector<u8> base = volume;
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
	for (const Do& d : options.start) {
		if (!run.apply(d)) {
			result.failure = "the start of the workload: " + run.wrong;
			return result;
		}
	}
	const u64 at_start = run.done;
	if (!options.start.empty()) {
		if (!fs.commit().done()) {
			result.failure = "the commit of the start failed";
			return result;
		}
		base = sim.image();
		sim.clear_run();
	}
	// The mount has committed something itself, and that may be lost too.
	const u64 first_txn = options.start.empty() ? fs.engine.mounted_txn() : fs.engine.durable_txn();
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
	sim.mark(Promise::synced_mark(run.done));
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
	const std::vector<Event>& events = result.events = sim.run().events;
	u64 seen = 0;
	for_each_state(base, sim.run(), cuts, [&](const DiskState& state) {
		const u64 number = seen++;
		if (options.only != ~u64{0} ? number != options.only
		                            : number % options.stride != options.seed % options.stride) {
			return true;
		}
		result.states++;
		const auto fail = [&](const std::string& what) {
			result.failure = what + "\n  cut before event " + std::to_string(state.cut) + " of " +
			                 std::to_string(events.size()) + ", loose writes there: [" +
			                 state.choice + "], seed " + std::to_string(options.seed) +
			                 "\n  KAOS_CRASH_REPLAY=<a file with this> runs it again:\n";
			CrashOptions one = options;
			one.only = number;
			result.failure += case_text(workload, one);
			return false;
		};
		Promise promise = Promise::before(events, state.cut);
		if (options.lying) {
			promise.synced = 0;
		}
		StateDisk disk(state);
		u64 ops = at_start;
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
			if (const std::string bad = promise.judge(txn, run.after.size() - 1, ops);
			    !bad.empty()) {
				return fail(bad);
			}
			if (const auto diff = differ(after, run.after[ops], options.lying)) {
				return fail("transaction " + std::to_string(txn) + " is not the state after " +
				            std::to_string(ops) + " operations: " + *diff);
			}
			// Step 6: a volume that looks good and has its free space wrong shows itself now.
			u64 ino = 0;
			if (!after.settle().done()) {
				return fail("what waited in the background does not come to its end");
			}
			if (!options.lying && !same_indexes(after.engine, run.after[ops])) {
				return fail("its indexes are not those that were made, all of them ready");
			}
			if (!after.create(1, "after the cut", kfs::kModeFile | 0644, ino).done() ||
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
