// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The device_manager's client (LLD-05.1 §3.3), for the vfs, net_server and tests. No libroot and no
// heap. Each call answers a KAOS_DEV_* tag; NOT_READY too if the manager has just ended.
#pragma once

#include <kaos/caller.hpp>
#include <kaos/devices/device.h>
#include <kaos/devices/manager.h>
#include <kstd/str_view.hpp>

namespace kaos::devices {

struct NodeRecord : kaos_device_node {
	kstd::StrView name() const { return {text, length[0]}; }
	kstd::StrView vendor() const { return {text + length[0], length[1]}; }
	kstd::StrView model() const { return {text + length[0] + length[1], length[2]}; }
	kstd::StrView serial() const { return {text + length[0] + length[1] + length[2], length[3]}; }
};
struct DriverRecord {
	uint32_t state = 0, why = 0, failures = 0, start_number = 0; // KAOS_PART_*, KAOS_WHY_*
	uint32_t path_length = 0;
	char path[200]{};
	kstd::StrView path_view() const { return {path, path_length}; }
};
struct TrustedRecord {
	bool live = false, quarantined = false;
	uint64_t pages = 0, lowest = 0, highest = 0;
	uint8_t length[2]{}; // the driver's name, the tree path
	char text[200]{};
	kstd::StrView driver() const { return {text, length[0]}; }
	kstd::StrView path() const { return {text + length[0], length[1]}; }
};

class Client
{
  public:
	explicit Client(kaos_handle_t manager = 0) : manager_(manager) {}

	struct Cursor {
		uint64_t generation = 0, at = 0;
		bool over = false;
	};
	// The next node. NOT_FOUND: there are no more. NOT_READY: the list has changed, and the cursor
	// is at its start again.
	uint32_t list(const Caller& me, Cursor& c, NodeRecord& out) const;
	uint32_t find(const Caller& me, kstd::StrView name, NodeRecord& out) const;
	uint32_t open(const Caller& me, uint32_t id, uint32_t access, kaos_handle_t& driver) const;
	// `ringer` rings at every change of the list. It stays the caller's to close.
	uint32_t watch(const Caller& me, uint64_t bits, kaos_handle_t ringer,
	               uint64_t& generation) const;
	uint32_t session(const Caller& me, uint32_t classes, uint32_t access,
	                 kaos_handle_t& badge) const;
	// `at` is 0 for the first and after the last.
	uint32_t drivers(const Caller& me, uint64_t& at, DriverRecord& out) const;
	uint32_t trusted(const Caller& me, uint64_t& at, TrustedRecord& out) const;

  private:
	uint32_t call(const Caller& me, uint64_t tag, uint32_t words, uint32_t caps,
	              uint32_t& reply) const;
	kaos_handle_t manager_;
};

} // namespace kaos::devices
