// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The session with a network driver (LLD-05.6 §5), for net_server and tests: the four rings, the
// pool, and who has a buffer. No libroot and no heap. One thread at a time. The driver is not
// trusted: a buffer that it did not have breaks the session.
#pragma once

#include <kaos/caller.hpp>
#include <kaos/devices/network.h>
#include <kaos/ring/user_world.hpp>
#include <kaos/service/shared.hpp>
#include <optional>
#include <span>

namespace kaos::devices {

class Network
{
  public:
	explicit Network(kaos_handle_t badge = 0) : badge_(badge) {} // it is the network's to close
	~Network() { close(); }
	Network(const Network&) = delete;
	Network& operator=(const Network&) = delete;
	void close();

	struct Link {
		bool up = false;
		uint32_t flags = 0, speed = 0;
		uint64_t changes = 0;
	};
	// Calls; each answers a KAOS_DEV_* tag, NOT_READY if the driver has ended.
	uint32_t info(const Caller& me, kaos_net_info& out) const;
	uint32_t link(const Caller& me, Link& out) const;
	uint32_t counters(const Caller& me, kaos_net_counters& out) const;
	uint32_t filter(const Caller& me, uint32_t flags, std::span<const uint64_t> addresses) const;
	uint32_t address(const Caller& me, uint64_t address) const;
	uint32_t open(const Caller& me, uint32_t offloads = 0, uint32_t slots = KAOS_NET_SLOTS,
	              uint32_t buffers = KAOS_NET_BUFFERS);
	void end(); // of the session

	uint32_t offloads() const { return offloads_; }
	uint32_t buffers() const { return buffers_; }
	std::span<std::byte> buffer(uint32_t i) const
	{
		return {pool_.at + size_t{i} * KAOS_NET_BUFFER, KAOS_NET_BUFFER};
	}
	// The pool's stack of buffers that nobody uses.
	uint32_t unused() const { return unused_; }
	bool take(uint32_t& buffer);
	void put(uint32_t buffer) { stack_[unused_++] = static_cast<uint16_t>(buffer); }

	// The frame's buffer is the driver's until next_sent() has it. False: there is no room.
	bool send(const kaos_net_frame& f);
	// Up to `n` unused buffers go to the driver, for frames to come. How many went.
	uint32_t give(uint32_t n);
	void ring(); // after these. wait() does it too.
	// A buffer that is the client's again; put() it back, or use it.
	bool next_sent(kaos_net_done& out);
	bool next_received(kaos_net_frame& out);
	uint32_t sending() const { return sending_; }
	uint32_t waiting() const { return given_; } // buffers for frames to come

	// Until a frame has come, `sent` buffers have come back (0: never mind) or the link has
	// changed. DONE; WOULD_BLOCK: it is `until` (0: no end); NOT_READY: the driver has ended, or
	// does not hold to the protocol.
	uint32_t wait(uint64_t until = 0, uint32_t sent = 0);
	bool link_changed(); // since the last time
	bool broken() const { return broken_; }

  private:
	using In = ring::Consumer<ring::UserWorld>;
	using Out = ring::Producer<ring::UserWorld>;
	bool came(uint32_t buffer); // back from the driver

	kaos_handle_t badge_ = 0, signal_ = 0, set_ = 0, bells_[2]{}, ringer_ = 0;
	service::Mapped mine_, theirs_, pool_;
	std::optional<Out> send_, free_;
	std::optional<In> sent_, received_;
	uint32_t slots_ = 0, buffers_ = 0, offloads_ = 0;
	uint32_t send_filled_ = 0, free_filled_ = 0, sending_ = 0, given_ = 0, unused_ = 0;
	bool broken_ = false, must_ring_ = false, gone_ = false, link_ = false;
	uint16_t stack_[KAOS_NET_BUFFERS_MAX]{};
	bool driver_has_[KAOS_NET_BUFFERS_MAX]{};
};

} // namespace kaos::devices
