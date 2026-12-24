// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// One open device, for libroot, the Device Kit and tests (LLD-05.4 §5): the generic calls. No
// libroot and no heap. One thread at a time. Each call answers a KAOS_DEV_* tag; NOT_READY if the
// driver has ended: the node is to be opened again.
#pragma once

#include <cstddef>
#include <cstdint>
#include <kaos/caller.hpp>
#include <kaos/devices/device.h>
#include <span>

namespace kaos::devices {

struct DeviceInfo {
	uint32_t device_class = 0, flags = 0;
	uint64_t size = 0, unit = 0; // ~0: a stream
};

class Device
{
  public:
	enum : uint32_t { kReadable = 1, kWritable = 2 };

	explicit Device(kaos_handle_t badge = 0) : badge_(badge) {} // it is the device's to close
	~Device() { close(); }
	Device(const Device&) = delete;
	Device& operator=(const Device&) = delete;
	void close();

	uint32_t info(const Caller& me, DeviceInfo& out) const;
	// Neither waits: WOULD_BLOCK. More than 224 bytes go through the region, if there is one.
	uint32_t read(const Caller& me, uint64_t offset, std::span<std::byte> to, uint32_t& count);
	uint32_t write(const Caller& me, uint64_t offset, std::span<const std::byte> from,
	               uint32_t& count);
	uint32_t control(const Caller& me, uint32_t op, std::span<const std::byte> in,
	                 std::span<std::byte> out, uint32_t& length) const;
	// After a WOULD_BLOCK of the same kind: DONE if it is time for another look. 0: no end.
	// Before the first one the bells are given, so the call is to be repeated: this says so too.
	uint32_t wait(const Caller& me, uint32_t what, uint64_t until);

  private:
	uint32_t call(const Caller& me, uint64_t tag, uint32_t words, uint32_t caps,
	              uint32_t& reply) const;
	bool region(const Caller& me);
	uint32_t bells(const Caller& me);

	kaos_handle_t badge_ = 0, signal_ = 0, set_ = 0, bells_[2]{};
	std::byte* region_ = nullptr;
	uint32_t region_size_ = 0;
	bool no_region_ = false;
};

} // namespace kaos::devices
