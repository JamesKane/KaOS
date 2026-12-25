// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-12.5: a disk in a test's memory that loses power. A run is recorded once, as events; a cut
// is a place in the record and a choice of which writes that were not yet durable are there,
// whole or torn. The workload does not run again for each cut.
#pragma once

#include <deque>
#include <functional>
#include <kaos/kfs/device.hpp>
#include <map>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

namespace kaos::test {

using kfs::u32;
using kfs::u64;
using kfs::u8;

struct Event {
	enum Kind : u8 { Write, WriteDone, Flush, FlushDone, Mark } kind = Mark;
	bool fua = false;
	u32 id = 0;
	u64 first = 0;
	u32 units = 0;
	u32 data = 0; // in the store of contents
	u64 mark = 0;
	bool operator==(const Event&) const = default;
};

struct SimOptions {
	u64 units = 0;
	u32 unit = 512;
	bool cache = true, fua = true;
	u64 seed = 1;
	unsigned depth = 32;   // requests that it takes at a time
	bool in_order = false; // completions as submitted; else as the seed says
};

struct CrashRun {
	std::vector<Event> events;
	std::vector<std::vector<u8>> contents;
};

class BlockSim final : public kfs::BlockDevice
{
  public:
	explicit BlockSim(const SimOptions& options);
	BlockSim(const SimOptions& options, std::vector<u8> image);

	kfs::BlockInfo info() const override;
	bool submit(const kfs::BlockRequest& request) override;
	bool next(kfs::BlockCompletion& out) override;

	// The test says something to the record: a transaction closed, a sync returned.
	void mark(u64 what);
	// From now on, the n-th request of this kind (counted from 1) fails; 0: none.
	void fail_write(u64 nth, bool medium = false) { fail_write_ = writes_ + nth, medium_ = medium; }
	// Every write that touches one of these units fails, as the medium's fault.
	void spoil(u64 first, u64 units) { spoiled_.insert({first, first + units}); }
	void fail_flush(u64 nth) { fail_flush_ = flushes_ + nth; }
	// FLUSH completes and does nothing (LLD-12.5 §4.5): the record has no Flush events.
	void lie_about_flush(bool lie) { lie_ = lie; }

	const CrashRun& run() const { return run_; }
	void clear_run() { run_ = CrashRun{}; }
	// What a reader sees now: every write that was sent.
	std::vector<u8>& image() { return image_; }
	u64 writes() const { return writes_; }
	u64 flushes() const { return flushes_; }
	std::size_t pending() const { return pending_.size(); }

  private:
	SimOptions options_;
	std::vector<u8> image_;
	std::deque<kfs::BlockRequest> pending_;
	CrashRun run_;
	std::mt19937_64 rng_;
	u64 writes_ = 0, flushes_ = 0, fail_write_ = 0, fail_flush_ = 0;
	std::unordered_map<u32, bool> failing_, worn_;
	std::map<u64, u64> spoiled_; // first unit; behind the last
	bool medium_ = false, lie_ = false;
};

struct CutOptions {
	u64 seed = 1;
	u32 unit = 512;
	bool cache = true;
	unsigned all_subsets = 8, sampled = 64, tearings = 3;
	// Writes that are torn wherever they are loose, besides the last of each choice.
	std::function<bool(const Event&)> tear_too;
	// The control of the simulator: loose writes are there only as a prefix of their order.
	bool prefix_only = false;
};

// What is on the disk after one cut: a view, cheap to make.
class DiskState
{
  public:
	std::size_t cut = 0; // events before it
	std::string choice;  // for the report
	u64 last_mark = 0;   // the last Mark before the cut for which keep(mark) was true
	void read(u64 unit, u32 units, u8* to) const;
	std::vector<u8> image() const;
	u64 units() const { return base_->size() / unit_; }
	u32 unit() const { return unit_; }

  private:
	friend void for_each_state(const std::vector<u8>&, const CrashRun&, const CutOptions&,
	                           const std::function<bool(const DiskState&)>&);
	friend class StateDisk;
	const std::vector<u8>* base_ = nullptr;
	std::unordered_map<u64, const u8*> over_; // unit: its bytes
	u32 unit_ = 512;
};

// Every state that a power cut may leave (LLD-12.5 §4.2, §4.3). `visit` false: stop.
void for_each_state(const std::vector<u8>& start, const CrashRun& run, const CutOptions& options,
                    const std::function<bool(const DiskState&)>& visit);

// A device over a state, for the mount after the cut: requests complete at once, in order.
class StateDisk final : public kfs::BlockDevice
{
  public:
	explicit StateDisk(const DiskState& state, bool cache = true) : state_(state), cache_(cache) {}
	kfs::BlockInfo info() const override
	{
		return {.units = state_.units(),
		        .unit = state_.unit(),
		        .cache = cache_,
		        .fua = true,
		        .discard = false};
	}
	bool submit(const kfs::BlockRequest& request) override;
	bool next(kfs::BlockCompletion& out) override;
	void read(u64 unit, u32 units, u8* to) const;
	u64 requests() const { return requests_; }

  private:
	const DiskState& state_;
	bool cache_;
	std::unordered_map<u64, std::vector<u8>> written_;
	std::deque<u32> done_;
	u64 requests_ = 0;
};

} // namespace kaos::test
