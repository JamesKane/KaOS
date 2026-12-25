// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/deviceclient/disk.hpp>

namespace kaos::devices {

using service::kcall;

namespace {

constexpr size_t kPage = 4096;
constexpr uint64_t kSignalCookie = 1, kBellCookie = 2;

uint32_t call(kaos_handle_t to, uint64_t tag, uint32_t words, uint32_t caps, kaos_sysret& r)
{
	r = kaos_syscall_short(KAOS_SYS_IPC_CALL, to, tag, kaos_meta(words, caps), 0, 0);
	return r.status == KAOS_OK                                     ? static_cast<uint32_t>(r.r1)
	       : r.status == KAOS_REVOKED || r.status == KAOS_CANCELED ? uint32_t{KAOS_DEV_NOT_READY}
	                                                               : uint32_t{KAOS_DEV_BAD_REQUEST};
}

} // namespace

void Disk::close()
{
	end();
	service::close(badge_);
}
void Disk::use(kaos_handle_t badge)
{
	close();
	badge_ = badge;
}
void Disk::end()
{
	out_.reset();
	in_.reset();
	mine_.drop();
	theirs_.drop();
	pool_.drop();
	service::close(set_);
	service::close(bell_);
	service::close(ringer_);
	service::close(signal_);
	for (Open& o : table_) {
		o = {};
	}
	open_ = filled_ = depth_ = 0;
	broken_ = must_ring_ = gone_ = false;
}

uint32_t Disk::info(const Caller& me, kaos_block_info& out) const
{
	kaos_sysret r{};
	const uint32_t tag = call(badge_, KAOS_DEV_INFO, 0, 0, r);
	if (tag == KAOS_DEV_DONE) {
		if (kaos_meta_words(r.r2) != 4 + sizeof out / 8 || me.words[0] != KAOS_DEVICE_BLOCK) {
			return KAOS_DEV_IO_ERROR;
		}
		__builtin_memcpy(&out, &me.words[4], sizeof out);
	}
	return tag;
}

uint32_t Disk::range(const Caller& me, uint64_t first, uint64_t count, uint32_t access,
                     kaos_handle_t& badge) const
{
	me.words[0] = first;
	me.words[1] = count;
	me.words[2] = access;
	kaos_sysret r{};
	const uint32_t tag = call(badge_, KAOS_BLOCK_RANGE, 3, 0, r);
	badge = tag == KAOS_DEV_DONE && kaos_meta_recv_caps(r.r2) == 1 ? me.words[0] : 0;
	return tag == KAOS_DEV_DONE && badge == 0 ? uint32_t{KAOS_DEV_NO_MEMORY} : tag;
}

uint32_t Disk::open(const Caller& me, uint32_t depth, uint64_t pool)
{
	if (depth == 0 || depth > KAOS_BLOCK_DEPTH_MAX || (depth & (depth - 1)) != 0) {
		return KAOS_DEV_BAD_REQUEST;
	}
	end();
	const uint64_t requests = kaos_block_requests_bytes(depth),
	               completions = kaos_block_completions_bytes(depth);
	signal_ = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	set_ = kcall(KAOS_SYS_WAITSET_CREATE).r1;
	const kaos_sysret bell = kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE, signal_, 1);
	bell_ = bell.r1;
	kaos_handle_t ringer = bell.r2, view = 0;
	const bool good =
	    bell.status == KAOS_OK && set_ != 0 &&
	    kcall(KAOS_SYS_WAITSET_WATCH, set_, signal_, 1, kSignalCookie).status == KAOS_OK &&
	    kcall(KAOS_SYS_WAITSET_WATCH, set_, bell_, KAOS_WS_PEER_GONE, kBellCookie).status ==
	        KAOS_OK &&
	    mine_.make(requests + kPage) &&
	    Out::format(mine_.at, requests, sizeof(kaos_block_request), depth, KAOS_BLOCK_REQUESTS) &&
	    In::format(mine_.at + requests, kPage) && mine_.seal();
	view = good ? service::copy_for(mine_.memory, false) : 0;
	if (view == 0) {
		service::close(ringer);
		end();
		return KAOS_DEV_NO_MEMORY;
	}
	me.words[0] = KAOS_BLOCK_VERSION;
	me.words[1] = depth;
	me.words[2] = pool;
	me.words[3] = view;
	me.words[4] = ringer;
	kaos_sysret r{};
	uint32_t tag = call(badge_, KAOS_BLOCK_SESSION, 5, 2, r);
	service::close(view);
	service::close(ringer); // else the driver's end would not show
	if (tag != KAOS_DEV_DONE) {
		end();
		return tag;
	}
	const uint64_t size = me.words[1];
	const uint32_t words = kaos_meta_words(r.r2), caps = kaos_meta_recv_caps(r.r2);
	kaos_handle_t got[KAOS_META_CAPS_MASK]{};
	for (uint32_t i = 0; i < caps; i++) {
		got[i] = me.words[words - caps + i];
	}
	bool right = words == 6 && caps == 3 && me.words[0] == depth && size % kPage == 0 &&
	             size != 0 && size <= KAOS_BLOCK_POOL_MAX && me.words[2] == completions + kPage &&
	             theirs_.take(got[0], completions + kPage, KAOS_PROT_READ) &&
	             pool_.take(got[2], size, uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE);
	if (right) {
		out_ = Out::attach(mine_.at, requests, theirs_.at + completions, kPage,
		                   sizeof(kaos_block_request), KAOS_BLOCK_REQUESTS);
		in_ = In::attach(mine_.at + requests, kPage, theirs_.at, completions,
		                 sizeof(kaos_block_completion), KAOS_BLOCK_COMPLETIONS);
		right = out_ && in_ && in_->slot_count() == depth;
		ringer_ = got[1];
		got[1] = 0;
	}
	for (kaos_handle_t& h : got) {
		service::close(h);
	}
	if (!right) {
		end();
		return KAOS_DEV_IO_ERROR; // it does not hold to the protocol
	}
	depth_ = depth;
	return tag;
}

bool Disk::submit(const kaos_block_request& r)
{
	if (!out_ || broken_ || open_ == depth_ || out_->space() <= filled_) {
		return false;
	}
	uint32_t at = 0;
	while (at + 1 < depth_ && table_[at].is) {
		at++;
	}
	kaos_block_request q = r;
	table_[at] = {.tag = r.tag, .is = true};
	q.tag = at;
	open_++;
	ring::there(out_).put(filled_++, &q);
	return true;
}
void Disk::ring()
{
	if (filled_ != 0) {
		must_ring_ = ring::there(out_).publish(filled_) || must_ring_;
		filled_ = 0;
	}
	if (must_ring_) {
		(void)kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, ringer_);
		must_ring_ = false;
	}
}

bool Disk::next(kaos_block_completion& out)
{
	if (!in_ || broken_ || in_->ready() == 0) {
		broken_ = broken_ || (in_ && in_->broken());
		return false;
	}
	ring::there(in_).get(0, &out);
	must_ring_ = ring::there(in_).release(1) || must_ring_;
#ifdef KAOS_DISK_FLAW_ANY_TAG
	out.tag %= KAOS_BLOCK_DEPTH_MAX;
#else
	if (out.tag >= depth_ || !table_[out.tag].is) {
		broken_ = true;
		return false;
	}
#endif
	Open& o = table_[out.tag];
	out.tag = o.tag;
	o = {};
	open_--;
	return true;
}

uint32_t Disk::wait(uint64_t until)
{
	if (!in_) {
		return KAOS_DEV_NOT_READY;
	}
	ring();
	for (;;) {
		if (broken_ || ring::there(in_).broken() || ring::there(out_).broken()) {
			broken_ = true;
			return KAOS_DEV_NOT_READY;
		}
		if (ring::there(in_).prepare_wait(1) == ring::Wait::go) {
			return KAOS_DEV_DONE;
		}
		if (ring::there(in_).ready() != 0) {
			ring::there(in_).end_wait();
			return KAOS_DEV_DONE;
		}
		if (gone_) { // and what it had completed is read
			return KAOS_DEV_NOT_READY;
		}
		// The bell is taken before the wait, and the ring looked at after it.
		if (kcall(KAOS_SYS_SIGNAL_WAIT, signal_, 1, 1 /* no wait */).status == KAOS_OK) {
			continue;
		}
		(void)kcall(KAOS_SYS_WAITSET_WATCH, set_, signal_, 1, kSignalCookie);
		kaos_wait_event e[2]{};
		const kaos_sysret r =
		    kcall(KAOS_SYS_WAITSET_WAIT, set_, reinterpret_cast<uint64_t>(e), 2, until);
		if (r.status != KAOS_OK) {
			return r.status == KAOS_TIMED_OUT ? uint32_t{KAOS_DEV_WOULD_BLOCK}
			                                  : uint32_t{KAOS_DEV_BAD_REQUEST};
		}
		for (uint64_t i = 0; i < r.r1; i++) {
			gone_ = gone_ || e[i].cookie == kBellCookie; // it is told once
		}
	}
}

bool Disk::sleep(kaos_handle_t set, uint64_t cookie)
{
	if (!in_) {
		return false;
	}
	ring();
	// The end is told once to each set. This session's own is asked here, so that it does not
	// matter what the caller did with the event in its set.
	kaos_wait_event e[2]{};
	const kaos_sysret r = kcall(KAOS_SYS_WAITSET_WAIT, set_, reinterpret_cast<uint64_t>(e), 2, 1);
	for (uint64_t i = 0; r.status == KAOS_OK && i < r.r1; i++) {
		gone_ = gone_ || e[i].cookie == kBellCookie;
	}
	for (;;) {
		if (broken_ || gone_ || ring::there(in_).broken() || ring::there(out_).broken() ||
		    ring::there(in_).prepare_wait(1) == ring::Wait::go) {
			return false;
		}
		if (ring::there(in_).ready() != 0) {
			ring::there(in_).end_wait();
			return false;
		}
		if (kcall(KAOS_SYS_SIGNAL_WAIT, signal_, 1, 1 /* no wait */).status != KAOS_OK) {
			break; // as in wait(): an old bell is taken, and the ring looked at after it
		}
	}
	return kcall(KAOS_SYS_WAITSET_WATCH, set, signal_, 1, cookie).status == KAOS_OK;
}

bool Disk::watch_end(kaos_handle_t set, uint64_t cookie) const
{
	return kcall(KAOS_SYS_WAITSET_WATCH, set, bell_, KAOS_WS_PEER_GONE, cookie).status == KAOS_OK;
}

} // namespace kaos::devices
