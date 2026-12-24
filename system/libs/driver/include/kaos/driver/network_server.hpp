// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Everything of a network driver but the device (LLD-05.6 §4): the session with its rings and pool,
// who has a buffer, the filter, the link, and a device that stops. The rings and the device are the
// line thread's; calls come to the thread of run(), which has the line thread do what touches them.
#pragma once

#include <kaos/driver/device.hpp>
#include <kaos/driver/line_thread.hpp>
#include <kaos/driver/net_core.hpp>
#include <kaos/ring/user_world.hpp>
#include <kaos/service/shared.hpp>

namespace kaos::driver {

inline constexpr uint32_t kNetHeld = 512; // buffers that the device has at once

struct NetSend {
	uint32_t token;   // below kNetHeld; comes back with sent()
	uint64_t address; // of the frame, in one piece
	uint16_t length;
	bool checksum; // to be made: from `start` on, to go to `start + offset`
	uint16_t start, offset;
};
struct NetFill {
	uint32_t token; // comes back with received()
	uint64_t address;
	uint16_t length;
};
struct NetLink {
	bool up = false;
	uint32_t flags = 0, speed = 0; // KAOS_NET_*, Mbit/s
};

// All of it is called on the line thread, once that runs.
class NetworkDevice
{
  public:
	virtual kaos_net_info info() = 0;
	virtual uint32_t send_room() = 0; // for so many more
	virtual uint32_t fill_room() = 0;
	virtual Status send(const NetSend& f) = 0;
	virtual Status fill(const NetFill& f) = 0;
	virtual void kick() {} // after one of these or several
	// What the device is done with: sent() and received() for each, `most` of either. True: there
	// may be more.
	virtual bool poll(uint32_t most) = 0;
	// Stops the device, which forgets all that it had, and starts it again without a buffer.
	virtual Status restart() = 0;

  protected:
	~NetworkDevice() = default;
};

class NetworkServer
{
  public:
	using P = SysPlatform;
	static constexpr uint64_t kDeviceTime = 2'000'000'000;

	// The device runs, without a buffer. Its line is on thread().loop already.
	Status open(Device<P>& d, NetworkDevice& device, const NetLink& link);
	void stop() { thread_.stop(); } // in detach()
	LineThread& thread() { return thread_; }
	static uint8_t access(uint64_t tag);
	bool probe(service::Ask& ask) const;
	void serve(service::Ask& ask, const Client& c);
	void closed(const Client& c);

	// The line thread's, after an interrupt.
	void pump();
	void link(const NetLink& l);
	// From poll().
	void sent(uint32_t token, bool good);
	void received(uint32_t token, uint32_t length, bool good, uint16_t flags);

  private:
	template <class T> using Opt = std::optional<T>;
	using In = ring::Consumer<ring::UserWorld>;
	using Out = ring::Producer<ring::UserWorld>;
	struct Session {
		uint64_t badge = 0; // 0: none
		uint32_t slots = 0, buffers = 0, offloads = 0;
		service::Mapped mine, theirs;
		kaos_handle_t bell = 0, frames = 0, link = 0; // its own bell; the client's ringers
		DmaRegion memory;
		Buffer<P> pool;
		Opt<In> send, free;
		Opt<Out> sent, received;
	};
	struct Held {
		uint32_t buffer = 0;
		enum : uint8_t { Free, Sends, Fills } is = Free;
		Loan<P> loan;
	};

	void session(service::Ask& ask, const Client& c);
	void filter(service::Ask& ask);
	void drop();       // the request thread's part of an end
	void let_go();     // the line thread's
	bool take_sends(); // false: the client broke a rule
	bool take_free();
	bool lend(uint32_t token);
	uint32_t token();
	void back(uint32_t buffer, uint32_t status);
	bool wanted(std::span<const std::byte> frame) const;
	void publish();
	bool sleep();
	void look();
	void restart();

	Device<P>* d_ = nullptr;
	NetworkDevice* device_ = nullptr;
	LineThread thread_;
	kaos_net_info info_{};
	kaos_handle_t signal_ = 0, news_ = 0; // for the line thread; and from it

	Session s_;
	bool open_ = false; // the rest is the line thread's
	NetCore core_;
	Held held_[kNetHeld];
	uint32_t next_token_ = 0, sends_ = 0, fills_ = 0, sent_filled_ = 0, received_filled_ = 0;
	bool ring_ = false, watching_ = false;
	uint64_t progress_ = 0; // when the device last sent something, or had nothing to send
	kaos_net_counters counters_{};
	NetLink link_;
	uint64_t link_changes_ = 0;

	struct Filter {
		uint32_t flags = 0, count = 0;
		uint64_t address[KAOS_NET_MULTICAST_MAX]{};
	};
	Filter filter_, coming_;
	uint64_t address_ = 0;
	bool more_ = false; // of FILTER
};

} // namespace kaos::driver
