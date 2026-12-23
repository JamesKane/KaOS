// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The server of a driver that others need (LLD-05.8 §3, §4.1, §4.2): it keeps the feeds, counts the
// users of each thing and turns a feed on in its order. The driver turns one thing on or off.
// No calls of the system's: it runs on a host.
#pragma once

#include <kaos/devices/provider.h>
#include <kaos/driver/status.hpp>

namespace kaos::driver {

struct Item { // one specifier: what, of which of the part's nodes
	uint8_t kind = 0, instance = 0, count = 0;
	uint32_t cells[3]{};
	friend bool operator==(const Item&, const Item&) = default;
};

struct ProviderDevice {
	virtual Status check(const Item& i) = 0; // may it be fed?
	virtual Status on(const Item& i) = 0;    // its first user; it may be on, or have been left half
	virtual Status off(const Item&) { return Status::Unsupported; } // the last user turns it off
	virtual bool is_on(const Item&)
	{
		return true;
	} // in the hardware, for a new start of this driver
	// Two that are one thing: a GPIO line whatever its flags, a regulator.
	virtual bool same(const Item& a, const Item& b) { return a == b; }
	virtual Expected<uint64_t> rate(const Item&, uint64_t /*lowest*/, uint64_t /*highest*/,
	                                bool /*its only user*/)
	{
		return {Status::Unsupported, 0};
	}
	virtual Expected<uint64_t> voltage(const Item&, uint64_t /*lowest*/, uint64_t /*highest*/,
	                                   bool /*its only user*/)
	{
		return {Status::Unsupported, 0};
	}
	virtual Status pins(const Item&) { return Status::Unsupported; }
	virtual Expected<uint32_t> field(const Item&, uint32_t /*0 or 4*/, uint32_t /*mask*/,
	                                 uint32_t /*value*/)
	{
		return {Status::Unsupported, 0};
	}
	virtual Status unlock(const Item&) { return Status::Unsupported; }
	virtual Expected<uint32_t> gpio(const Item&, uint32_t /*KAOS_GPIO_*/, uint32_t /*value*/)
	{
		return {Status::Unsupported, 0};
	}
	// `bell` is the device's to close if this is Ok: it rings it at the edges in the mask.
	virtual Status events(const Item&, uint32_t /*edges*/, uint64_t /*bell*/)
	{
		return Status::Unsupported;
	}
	// In place; the reply's bytes from word 0 on. `why` goes with an error.
	virtual Status transfer(const Item&, const void* /*out*/, uint32_t /*bytes*/, void* /*in*/,
	                        uint32_t /*bytes*/, uint64_t& /*why*/)
	{
		return Status::Unsupported;
	}
	virtual Status power(uint32_t /*KAOS_POWER_*/) { return Status::Unsupported; }
	virtual Expected<uint64_t> time(bool /*set*/, uint64_t /*UTC seconds*/)
	{
		return {Status::Unsupported, 0};
	}
	virtual void settle() {} // 10 µs: between the last clock and the first reset

  protected:
	~ProviderDevice() = default;
};

inline constexpr uint32_t kUsersMax = 128, kTransferMax = 224;

// The words of a request, over which its answer is written, and its one capability.
struct Request {
	uint64_t tag = 0;
	uint64_t* words = nullptr;
	uint32_t count = 0;
	uint64_t cap = 0; // taken if it is 0 afterwards
};
struct Answer {
	Status status = Status::Unsupported;
	uint32_t words = 0;
};

class ProviderServer
{
  public:
	explicit ProviderServer(ProviderDevice& device) : device_(device) {}

	// `manager`: it came on the device_manager's badge; else on the peer's with this serial.
	Answer serve(bool manager, uint64_t serial, Request& r);

	uint32_t users(const Item& i) const; // that have it on

  private:
	struct Feed {
		uint64_t serial = 0; // 0: free
		uint8_t items = 0;
		bool whole = false; // MORE is over
		uint32_t on = 0;    // a bit for each item
		Item item[KAOS_FEED_ITEMS_MAX];
	};
	Answer feed(Request& r);
	Answer from_peer(Feed& f, Request& r);
	Status turn_on(Feed& f, uint32_t i);
	Status turn_off(Feed& f, uint32_t i);
	Feed* find(uint64_t serial);

	ProviderDevice& device_;
	Feed feeds_[kUsersMax];
};

} // namespace kaos::driver
