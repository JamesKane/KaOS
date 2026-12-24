// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The calls that every device answers, 3 to 8 (LLD-05.4 §3, §4): BeOS's hooks. No call waits: a
// read or a write that cannot go on arms the client's bell. For a driver with one Loop; readable()
// and writable() may come from another thread too, once what they tell of is there, and from inside
// a GenericDevice's own functions.
#pragma once

#include <kaos/driver/arming.hpp>
#include <kaos/driver/clients.hpp>
#include <kaos/service/ask.hpp>
#include <kaos/service/lock.hpp>
#include <span>

namespace kaos::driver {

inline constexpr uint32_t kInlineMax = 224, kControlMax = 216, kRegionSize = 64 * 1024,
                          kRegionsMax = 16;
inline constexpr uint64_t kNoSize = ~uint64_t{0};

struct Info {
	uint32_t device_class = 0, version = 1, flags = 0;
	uint64_t size = kNoSize; // bytes; a stream has none, and its offsets mean nothing
	uint32_t unit = 1;       // of offsets and lengths
};

// What a driver implements, one for each node. Never called twice at once. A count may be less than
// was asked for; 0 is the end; WouldBlock is "nothing yet". A length of 0 asks whether one could go
// on. The span may be a client's memory: it is written once, front to back, and never read.
struct GenericDevice {
	virtual Info info() = 0;
	virtual Expected<uint32_t> read(const Client&, uint64_t /*offset*/, std::span<std::byte>)
	{
		return {Status::Unsupported, 0};
	}
	virtual Expected<uint32_t> write(const Client&, uint64_t /*offset*/, std::span<const std::byte>)
	{
		return {Status::Unsupported, 0};
	}
	// WouldBlock arms the bell of write().
	virtual Expected<uint32_t> control(const Client&, uint32_t /*op*/, std::span<const std::byte>,
	                                   std::span<std::byte>)
	{
		return {Status::Unsupported, 0};
	}
	virtual uint8_t access(uint32_t /*op*/) { return KAOS_ACCESS_CONTROL; }
	virtual void left(const Client&) {} // it has closed the device

  protected:
	~GenericDevice() = default;
};

class GenericServer
{
  public:
	GenericServer() = default;
	GenericServer(const GenericServer&) = delete;
	GenericServer& operator=(const GenericServer&) = delete;

	// The node with that index in this driver.
	static constexpr uint32_t kDevices = 16;
	void add(uint32_t index, GenericDevice& device)
	{
		wrong(index >= kDevices);
		devices_[index] = &device;
	}

	// What a tag needs before serve(). REGION and CONTROL are looked at there.
	static constexpr uint8_t access(uint64_t tag)
	{
		return tag == KAOS_DEV_READ    ? KAOS_ACCESS_READ
		       : tag == KAOS_DEV_WRITE ? KAOS_ACCESS_WRITE
		                               : 0;
	}
	// False: it is none of these calls.
	bool serve(service::Ask& ask, Client& c);
	void closed(const Client& c);
	// PROBE, on any badge for a node of this driver's. False: it has none with that index.
	bool probe(service::Ask& ask) const;

	void readable(uint32_t index) { ring(index, 0); }
	void writable(uint32_t index) { ring(index, 1); }

  private:
	struct Session {
		kaos_handle_t bell[2]{};
		uint32_t armed[2]{};
		uint8_t index = 0, region = 0; // one more than its place
	};
	struct Region {
		kaos_handle_t memory = 0;
		std::byte* data = nullptr;
	};
	void ring(uint32_t index, uint32_t which);
	void ring_armed(uint32_t index, uint32_t which);
	class Inside; // a call of a device's function, with the lock
	template <class F> Expected<uint32_t> ask_device(Session& s, uint32_t which, F&& f);
	void read(service::Ask& ask, const Client& c, Session& s, GenericDevice& d);
	void write(service::Ask& ask, const Client& c, Session& s, GenericDevice& d);
	void control(service::Ask& ask, const Client& c, Session& s, GenericDevice& d);
	void bells(service::Ask& ask, const Client& c, Session& s);
	void region(service::Ask& ask, const Client& c, Session& s);

	service::Lock lock_;               // a look at the device and the arming are one step
	const uint64_t* inside_ = nullptr; // whose call it is: that thread's words
	uint32_t after_[2]{};              // nodes that it rings for when it is over
	GenericDevice* devices_[kDevices]{};
	Session sessions_[kClientsMax]{};
	Region regions_[kRegionsMax]{};
	std::byte copy_[kRegionSize]{}; // of what a client writes: it may change it all the time
};

} // namespace kaos::driver
