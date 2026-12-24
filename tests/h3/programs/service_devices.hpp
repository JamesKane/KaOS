// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the clients of the device_manager share: service_devices.cpp, whose devices the host's test
// plays, and service_virtio.cpp, whose devices are QEMU's.
#pragma once

#include "fake.hpp"
#include "service.hpp"

#include <initializer_list>
#include <kaos/deviceclient/deviceclient.hpp>
#include <kaos/devices/device.h>

namespace scenario {

inline constexpr uint64_t kSecond = 1'000'000'000;

kaos::devices::Client manager();
// The manager has started again.
void find_manager(uint64_t& generation);
void end_manager_once(); // as `debug_server`; until the next one is there
kaos::devices::DriverRecord driver(kstd::StrView path);
kaos::devices::DriverRecord wait_for(kstd::StrView path, uint32_t state, uint32_t start = 0,
                                     uint64_t seconds = 100);
void running(std::initializer_list<const char*> paths);

// A node by its name, open. While its driver starts again, it is not there.
class Open
{
  public:
	explicit Open(kstd::StrView name, uint32_t access = KAOS_ACCESS_ALL);
	~Open() { kaos::service::close(handle_); }
	Open(const Open&) = delete;
	Open& operator=(const Open&) = delete;

	kaos_sysret raw(uint64_t tag, uint64_t a = 0, uint64_t b = 0) const;
	// The status in the reply; `one` and `two` are its words.
	uint64_t ask(uint64_t tag, uint64_t a = 0, uint64_t b = 0);
	uint64_t state(uint64_t word); // of a fake device
	void die() const;
	uint64_t one = 0, two = 0;

  private:
	kaos_handle_t handle_ = 0;
};

} // namespace scenario
