// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// One session with a block driver (LLD-05.5 §5), for the vfs, file systems and tests: the rings,
// the pool, and which requests are open. No libroot and no heap. One thread at a time. The driver
// is not trusted: a completion that answers no open request breaks the session.
#pragma once

#include <kaos/caller.hpp>
#include <kaos/devices/disk.h>
#include <kaos/ring/user_world.hpp>
#include <kaos/service/shared.hpp>
#include <optional>
#include <span>

namespace kaos::devices {

class Disk
{
  public:
	explicit Disk(kaos_handle_t badge = 0) : badge_(badge) {} // it is the disk's to close
	~Disk() { close(); }
	Disk(const Disk&) = delete;
	Disk& operator=(const Disk&) = delete;
	void close();
	void use(kaos_handle_t badge); // another one, after the driver's end; no session is open yet

	// Calls; each answers a KAOS_DEV_* tag, NOT_READY if the driver has ended.
	uint32_t info(const Caller& me, kaos_block_info& out) const;
	uint32_t range(const Caller& me, uint64_t first, uint64_t count, uint32_t access,
	               kaos_handle_t& badge) const;
	// `depth` is a power of two; the pool may become smaller. Again after an end: the badge stays.
	uint32_t open(const Caller& me, uint32_t depth = KAOS_BLOCK_DEPTH,
	              uint64_t pool = KAOS_BLOCK_POOL);
	void end(); // of the session

	std::span<std::byte> pool() const { return {pool_.at, pool_.size}; }
	uint32_t open_requests() const { return open_; }

	// False: as many are open as there may be, or the session is over. The bytes in the pool are
	// the driver's until the completion.
	bool submit(const kaos_block_request& r);
	void ring(); // after one submit() or several
	// False: there is none.
	bool next(kaos_block_completion& out);
	// Until there may be a completion. DONE; WOULD_BLOCK: it is `until` (0: no end); NOT_READY: the
	// driver has ended, or does not hold to the protocol. What is open then is to be submitted to
	// the next one (§4.7).
	uint32_t wait(uint64_t until = 0);
	// For a thread that waits for other things too, in a wait set of its own. True: it may sleep;
	// a completion raises the event `cookie` there. False: there may be one already, or the
	// driver has ended: next(), and then wait() says which.
	bool sleep(kaos_handle_t set, uint64_t cookie);
	// The session is over, and what the driver had completed is read: wait() will not wait.
	bool ended() { return !in_ || ((broken_ || gone_) && in_->ready() == 0); }
	// The driver's end raises `cookie` there, once. For this session.
	bool watch_end(kaos_handle_t set, uint64_t cookie) const;
	bool broken() const { return broken_; }

  private:
	using In = ring::Consumer<ring::UserWorld>;
	using Out = ring::Producer<ring::UserWorld>;
	struct Open {
		uint64_t tag = 0;
		bool is = false;
	};

	kaos_handle_t badge_ = 0, signal_ = 0, set_ = 0, bell_ = 0, ringer_ = 0;
	service::Mapped mine_, theirs_, pool_;
	std::optional<Out> out_;
	std::optional<In> in_;
	uint32_t depth_ = 0, open_ = 0, filled_ = 0;
	bool broken_ = false, must_ring_ = false, gone_ = false;
	Open table_[KAOS_BLOCK_DEPTH_MAX]; // the tag on the wire is a place in it
};

} // namespace kaos::devices
