// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/devices/device.h>
#include <kaos/driver/block_core.hpp>

namespace kaos::driver {

void BlockCore::open(uint32_t session, const BlockRange& range, uint32_t depth, uint64_t pool)
{
	Session& s = sessions_[session];
	wrong(s.open || s.open_jobs != 0 || depth > KAOS_BLOCK_DEPTH_MAX || pool > KAOS_BLOCK_POOL_MAX);
	s = {};
	s.open = true;
	s.range = range;
	s.depth = depth;
	s.pool = pool;
}

void BlockCore::close(uint32_t session)
{
	Session& s = sessions_[session];
	s.open = false;
	for (uint32_t c = 0; c < 2; c++) {
		for (uint16_t i = pop(s.queue[c]); i != kNone; i = pop(s.queue[c])) {
			queued_[c]--;
			over(i, KAOS_DEV_GONE, 0, [](uint32_t, const kaos_block_completion&) {});
		}
	}
}

uint32_t BlockCore::check(const Session& s, const kaos_block_request& r) const
{
	const bool data = has_data(r.op), flush = r.op == KAOS_BLOCK_FLUSH;
	const uint32_t flags =
	    uint32_t{KAOS_BLOCK_SYNC} |
	    (writes(r.op) && r.op != KAOS_BLOCK_DISCARD ? uint32_t{KAOS_BLOCK_WITH_FUA} : 0U);
	if (r.op < KAOS_BLOCK_READ || r.op > KAOS_BLOCK_WRITE_ZEROES || (r.flags & ~flags) != 0 ||
	    r.reserved[0] != 0 || r.reserved[1] != 0 || (!data && r.offset != 0) ||
	    (flush && (r.first != 0 || r.blocks != 0))) {
		return KAOS_DEV_BAD_REQUEST;
	}
	if ((s.range.access & (r.op == KAOS_BLOCK_READ ? KAOS_ACCESS_READ : KAOS_ACCESS_WRITE)) == 0 ||
	    (writes(r.op) && (info_.flags & KAOS_BLOCK_READ_ONLY) != 0)) {
		return KAOS_DEV_NOT_ALLOWED;
	}
	if (flush) {
		return KAOS_DEV_DONE;
	}
	if (r.blocks == 0 || r.blocks > info_.transfer_blocks) {
		return KAOS_DEV_BAD_REQUEST;
	}
#ifdef KAOS_BLOCK_FLAW_OVERFLOW
	if (r.first + r.blocks > s.range.count) {
#else
	if (r.first > s.range.count || r.blocks > s.range.count - r.first) {
#endif
		return KAOS_DEV_BAD_REQUEST;
	}
	const uint64_t n = uint64_t{r.blocks} * info_.block_size;
	if (data &&
	    (r.offset % KAOS_BLOCK_POOL_UNIT != 0 || r.offset > s.pool || n > s.pool - r.offset)) {
		return KAOS_DEV_BAD_REQUEST;
	}
	if ((r.op == KAOS_BLOCK_DISCARD && (info_.flags & KAOS_BLOCK_CAN_DISCARD) == 0) ||
	    (r.op == KAOS_BLOCK_WRITE_ZEROES && (info_.flags & KAOS_BLOCK_ZEROES) == 0)) {
		return KAOS_DEV_UNSUPPORTED;
	}
	return KAOS_DEV_DONE;
}

// Two owners of a piece of the pool would destroy data without a sign, unless both only read it.
bool BlockCore::mark(Session& s, const Job& j) const
{
	if (!has_data(j.op)) {
		return true;
	}
	const uint64_t from = j.offset / KAOS_BLOCK_POOL_UNIT,
	               to = (j.offset + bytes(j) - 1) / KAOS_BLOCK_POOL_UNIT;
	const bool read = j.op == KAOS_BLOCK_READ;
#ifndef KAOS_BLOCK_FLAW_NO_MARKS
	for (uint64_t u = from; u <= to; u++) {
		if (read ? s.marks[u] != 0 : s.marks[u] == kRead) {
			return false;
		}
	}
#endif
	for (uint64_t u = from; u <= to; u++) {
		s.marks[u] = read ? kRead : static_cast<uint16_t>(s.marks[u] + 1);
	}
	return true;
}
void BlockCore::unmark(Session& s, const Job& j) const
{
	if (!has_data(j.op)) {
		return;
	}
	const uint64_t to = (j.offset + bytes(j) - 1) / KAOS_BLOCK_POOL_UNIT;
	for (uint64_t u = j.offset / KAOS_BLOCK_POOL_UNIT; u <= to; u++) {
		s.marks[u] = j.op == KAOS_BLOCK_READ ? uint16_t{0} : static_cast<uint16_t>(s.marks[u] - 1);
	}
}

void BlockCore::push(List& l, uint16_t i, bool front)
{
	if (l.first == kNone) {
		jobs_[i].next = kNone;
		l = {.first = i, .last = i};
	} else if (front) {
		jobs_[i].next = l.first;
		l.first = i;
	} else {
		jobs_[i].next = kNone;
		jobs_[l.last].next = i;
		l.last = i;
	}
}
uint16_t BlockCore::pop(List& l)
{
	const uint16_t i = l.first;
	if (i != kNone) {
		l.first = jobs_[i].next;
	}
	return i;
}

bool BlockCore::submit(uint32_t session, const kaos_block_request& r, uint32_t& status)
{
	wrong(session >= kBlockSessions);
	Session& s = sessions_[session];
	wrong(!s.open || s.open_jobs >= s.depth);
	status = check(s, r);
	if (status != KAOS_DEV_DONE) {
		return false;
	}
	if (r.op == KAOS_BLOCK_FLUSH && (info_.flags & KAOS_BLOCK_CACHE) == 0) {
		return false; // what is completed is durable
	}
	uint32_t at = session * KAOS_BLOCK_DEPTH_MAX;
	const uint32_t end = at + KAOS_BLOCK_DEPTH_MAX;
	while (at < end && jobs_[at].state != State::Free) {
		at++;
	}
	if (at == end) { // not while open_jobs is right
		status = KAOS_DEV_BUSY;
		return false;
	}
	const bool sync = (r.flags & KAOS_BLOCK_SYNC) != 0;
	const Job j{.tag = r.tag,
	            .first = r.op == KAOS_BLOCK_FLUSH ? 0 : s.range.first + r.first,
	            .offset = r.offset,
	            .blocks = r.blocks,
	            .op = r.op,
	            .next = kNone,
	            .state = State::Queued,
	            .tries = 0,
	            .fua = (r.flags & KAOS_BLOCK_WITH_FUA) != 0,
	            .sync = sync};
	if (!mark(s, j)) {
		status = KAOS_DEV_BUSY;
		return false;
	}
	jobs_[at] = j;
	s.open_jobs++;
	push(s.queue[sync ? 0 : 1], static_cast<uint16_t>(at));
	queued_[sync ? 0 : 1]++;
	return true;
}

uint64_t BlockCore::cost(const Job& j) const
{
	if (!has_data(j.op)) {
		return kBlockQuantum;
	}
	return bytes(j) > KAOS_BLOCK_POOL_UNIT ? bytes(j) : uint64_t{KAOS_BLOCK_POOL_UNIT};
}

// Deficit round robin over the sessions that have work in the class, of which there is one.
uint16_t BlockCore::turn(uint32_t c)
{
#ifdef KAOS_BLOCK_FLAW_ONE_QUEUE
	for (Session& s : sessions_) {
		if (s.queue[c].first != kNone) {
			return pop(s.queue[c]);
		}
	}
#endif
	for (;;) {
		Session& s = sessions_[cursor_[c]];
		if (s.queue[c].first == kNone) {
			s.deficit[c] = 0;
		} else if (const uint64_t n = cost(jobs_[s.queue[c].first]); n <= s.deficit[c]) {
			s.deficit[c] -= n;
			return pop(s.queue[c]);
		}
		cursor_[c] = (cursor_[c] + 1) % kBlockSessions;
		sessions_[cursor_[c]].deficit[c] += kBlockQuantum;
	}
}

bool BlockCore::next(BlockWork& out)
{
	for (;;) {
		if (!flushing_ && waiting_.first != kNone) {
			covered_ = waiting_;
			waiting_ = {};
			flushing_ = true;
			for (Session& s : sessions_) {
				s.covered = s.dirty;
				s.dirty = false;
			}
			out = {.token = kFlushToken, .op = KAOS_BLOCK_FLUSH};
			return true;
		}
		if (queued_[0] + queued_[1] == 0) {
			return false;
		}
		uint32_t c = queued_[0] != 0 ? 0 : 1;
		const bool both = queued_[0] != 0 && queued_[1] != 0;
		if (!both) {
			tilt_ = 0;
		} else if (tilt_ >= int64_t{kBlockSyncShare} * kBlockQuantum) {
			c = 1;
		}
		const uint16_t i = turn(c);
		if (i >= kFlushToken) { // not while queued_ is right
			wrong(true);
			return false;
		}
		Job& j = jobs_[i];
		queued_[c]--;
		if (both) {
			const auto n = static_cast<int64_t>(cost(j));
			tilt_ += c == 0 ? n : -int64_t{kBlockSyncShare} * n;
		}
		if (j.op == KAOS_BLOCK_FLUSH) {
			j.state = State::Waits;
#ifdef KAOS_BLOCK_FLAW_JOINS
			push(flushing_ ? covered_ : waiting_, i);
#else
			push(waiting_, i); // one that runs began before it, and may miss what it is for
#endif
			continue;
		}
		j.state = State::Device;
		out = {.token = i,
		       .op = j.op,
		       .fua = j.fua && (info_.flags & KAOS_BLOCK_FUA) != 0,
		       .session = static_cast<uint32_t>(i) / KAOS_BLOCK_DEPTH_MAX,
		       .first = j.first,
		       .blocks = j.blocks,
		       .offset = j.offset};
		return true;
	}
}

void BlockCore::again(uint32_t token)
{
	if (token == kFlushToken) {
		wrong(!flushing_);
		flushing_ = false;
		for (Session& s : sessions_) {
			s.dirty = s.dirty || s.covered;
			s.covered = false;
		}
		for (uint16_t i = pop(covered_); i != kNone; i = pop(covered_)) {
			push(waiting_, i);
		}
		return;
	}
	wrong(token > kFlushToken || jobs_[token].state != State::Device);
	const uint32_t n = token / KAOS_BLOCK_DEPTH_MAX, c = jobs_[token].sync ? 0 : 1;
	if (!sessions_[n].open) { // nobody waits for it
		over(static_cast<uint16_t>(token), KAOS_DEV_GONE, 0,
		     [](uint32_t, const kaos_block_completion&) {});
		return;
	}
	jobs_[token].state = State::Queued;
	push(sessions_[n].queue[c], static_cast<uint16_t>(token), true);
	queued_[c]++;
}

} // namespace kaos::driver
