// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a block driver decides (LLD-05.5 §4.3 to §4.6): which requests are good, whose turn it is,
// who has a piece of a pool, and what a flush covers. No calls: it runs on a host. One thread.
#pragma once

#include <kaos/devices/disk.h>
#include <kaos/driver/status.hpp>

namespace kaos::driver {

inline constexpr uint32_t kBlockSessions = 16, kBlockTries = 3;
inline constexpr uint32_t kBlockQuantum = 256 << 10, kBlockSyncShare = 7; // to 1 of the others

struct BlockInfo { // of the device
	uint64_t blocks = 0;
	uint32_t block_size = 512, physical_size = 512, atomic_blocks = 1;
	uint32_t transfer_blocks = 1; // most in one request
	uint32_t flags = 0;           // KAOS_BLOCK_CACHE and those after it
	uint32_t discard_blocks = 1;
};
struct BlockRange {
	uint64_t first = 0, count = 0;
	uint8_t access = 0; // KAOS_ACCESS_*
};
struct BlockWork { // for the device
	uint32_t token = 0;
	uint16_t op = 0;
	bool fua = false;
	uint32_t session = 0;
	uint64_t first = 0; // of the device
	uint32_t blocks = 0;
	uint64_t offset = 0; // in the session's pool
};

class BlockCore
{
  public:
	static constexpr uint32_t kFlushToken = kBlockSessions * KAOS_BLOCK_DEPTH_MAX;

	void device(const BlockInfo& info) { info_ = info; }
	const BlockInfo& info() const { return info_; }

	void open(uint32_t session, const BlockRange& range, uint32_t depth, uint64_t pool);
	// What it has not given to the device is forgotten. Its pool is free once idle().
	void close(uint32_t session);
	bool idle(uint32_t session) const { return sessions_[session].open_jobs == 0; }
	uint32_t open_jobs(uint32_t session) const { return sessions_[session].open_jobs; }

	// A copy of a slot. True: it is taken, and ends in finish(). Else its end is in `status`. At
	// most `depth` may be open.
	bool submit(uint32_t session, const kaos_block_request& r, uint32_t& status);
	// The next for the device, which has room for one.
	bool next(BlockWork& out);
	// The device is done with it, or never had it. `block` counts from the start of the device.
	// `end(session, const kaos_block_completion&)` for each request that is over. `from`:
	// an IO_ERROR is tried again but for the last one; what the device itself says each time is
	// that these blocks cannot be done, MEDIUM.
	enum class From : uint8_t { Device, Server, Last };
	template <class F>
	void finish(uint32_t token, uint32_t status, uint64_t block, F&& end, From from = From::Device);
	// The device was reset, and has forgotten it: it is to be given it once more.
	void again(uint32_t token);
	// The medium is gone: ends all but what the device has.
	template <class F> void gone(F&& end);

  private:
	static constexpr uint16_t kNone = 0xFFFF, kRead = 0xFFFF;
	static constexpr uint32_t kUnits = KAOS_BLOCK_POOL_MAX / KAOS_BLOCK_POOL_UNIT;
	enum class State : uint8_t { Free, Queued, Device, Waits };
	struct Job {
		uint64_t tag, first, offset; // `first` of the device
		uint32_t blocks;
		uint16_t op, next;
		State state;
		uint8_t tries;
		bool fua, sync;
	};
	struct List {
		uint16_t first = kNone, last = kNone;
	};
	struct Session {
		bool open = false;
		// Of the device's cache: writes that were completed and no flush has covered; those that
		// the running one does; and whether one failed that this session has not heard of.
		bool dirty = false, covered = false, lost = false;
		uint32_t depth = 0, open_jobs = 0;
		uint64_t pool = 0;
		BlockRange range;
		List queue[2]; // SYNC, and the rest
		uint64_t deficit[2]{};
		uint16_t marks[kUnits]{}; // how many writes have it, or kRead
	};

	uint32_t check(const Session& s, const kaos_block_request& r) const;
	uint64_t bytes(const Job& j) const { return uint64_t{j.blocks} * info_.block_size; }
	static bool has_data(uint16_t op) { return op == KAOS_BLOCK_READ || op == KAOS_BLOCK_WRITE; }
	static bool writes(uint16_t op) { return op != KAOS_BLOCK_READ && op != KAOS_BLOCK_FLUSH; }
	uint64_t cost(const Job& j) const;
	bool mark(Session& s, const Job& j) const;
	void unmark(Session& s, const Job& j) const;
	void push(List& l, uint16_t i, bool front = false);
	uint16_t pop(List& l);
	uint16_t turn(uint32_t c);
	template <class F> void over(uint16_t i, uint32_t status, uint64_t block, F&& end);

	BlockInfo info_;
	Session sessions_[kBlockSessions];
	Job jobs_[kFlushToken]{};
	uint32_t queued_[2]{}, cursor_[2]{};
	int64_t tilt_ = 0;       // how far SYNC is ahead of its share
	List waiting_, covered_; // for the next flush, and for the one that the device has
	bool flushing_ = false;
};

template <class F> void BlockCore::over(uint16_t i, uint32_t status, uint64_t block, F&& end)
{
	const uint32_t n = i / KAOS_BLOCK_DEPTH_MAX;
	Session& s = sessions_[n];
	Job& j = jobs_[i];
	unmark(s, j);
	j.state = State::Free;
	s.open_jobs--;
	if (!s.open) {
		return;
	}
	if (status == KAOS_DEV_DONE && writes(j.op) && !j.fua) {
		s.dirty = true;
	}
	const bool where = status == KAOS_DEV_IO_ERROR || status == KAOS_BLOCK_MEDIUM;
	const uint64_t at = block >= j.first && block - j.first < j.blocks ? block : j.first;
	end(n,
	    kaos_block_completion{.tag = j.tag,
	                          .status = status,
	                          .reserved = 0,
	                          .block = where && j.op != KAOS_BLOCK_FLUSH ? at - s.range.first : 0,
	                          .reserved1 = 0});
}

template <class F>
void BlockCore::finish(uint32_t token, uint32_t status, uint64_t block, F&& end, From from)
{
	if (token == kFlushToken) {
		wrong(!flushing_);
		flushing_ = false;
		const bool good = status == KAOS_DEV_DONE;
		for (Session& s : sessions_) {
#ifndef KAOS_BLOCK_FLAW_FORGETS
			s.lost = s.lost || (!good && s.covered);
#endif
			s.covered = false;
		}
		bool told[kBlockSessions]{};
		for (uint16_t i = pop(covered_); i != kNone; i = pop(covered_)) {
			const uint32_t n = i / KAOS_BLOCK_DEPTH_MAX;
			const bool flush = jobs_[i].op == KAOS_BLOCK_FLUSH;
			told[n] = told[n] || flush;
			// A good one after a bad one that this session has not heard of says nothing of what
			// the bad one lost.
			over(i, good && flush && sessions_[n].lost ? uint32_t{KAOS_DEV_IO_ERROR} : status, 0,
			     end);
		}
		for (uint32_t n = 0; n < kBlockSessions; n++) {
			sessions_[n].lost = sessions_[n].lost && !told[n];
		}
		return;
	}
	wrong(token > kFlushToken || jobs_[token].state != State::Device);
	const auto i = static_cast<uint16_t>(token);
	Job& j = jobs_[i];
	Session& s = sessions_[i / KAOS_BLOCK_DEPTH_MAX];
	if (status == KAOS_DEV_IO_ERROR && from != From::Last && s.open && ++j.tries < kBlockTries) {
		j.state = State::Queued;
		push(s.queue[j.sync ? 0 : 1], i, true);
		queued_[j.sync ? 0 : 1]++;
		return;
	}
	if (status == KAOS_DEV_IO_ERROR && from == From::Device) {
		status = KAOS_BLOCK_MEDIUM;
	}
#ifndef KAOS_BLOCK_FLAW_NO_FUA
	const uint32_t both = uint32_t{KAOS_BLOCK_CACHE} | KAOS_BLOCK_FUA;
	if (status == KAOS_DEV_DONE && j.fua && (info_.flags & both) == KAOS_BLOCK_CACHE) {
		j.state = State::Waits; // the device cannot do it: a flush after it
		push(waiting_, i);
		return;
	}
#endif
	over(i, status, block, end);
}

template <class F> void BlockCore::gone(F&& end)
{
	for (uint32_t n = 0; n < kBlockSessions; n++) {
		for (uint32_t c = 0; c < 2; c++) {
			for (uint16_t i = pop(sessions_[n].queue[c]); i != kNone;
			     i = pop(sessions_[n].queue[c])) {
				queued_[c]--;
				over(i, KAOS_DEV_GONE, 0, end);
			}
		}
	}
	for (uint16_t i = pop(waiting_); i != kNone; i = pop(waiting_)) {
		over(i, KAOS_DEV_GONE, 0, end);
	}
}

} // namespace kaos::driver
