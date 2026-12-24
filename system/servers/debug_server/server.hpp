// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// debug_server (LLD-03.7): what its threads share. The receiver answers calls from the records and
// never waits; the collector stops a broken team, reads it and ends it; the writer has the time to
// wait for others.
#pragma once

#include <kaos/abi/ipc.h>
#include <kaos/debugclient/protocol.h>
#include <kaos/logclient/protocol.h>
#include <kaos/service/service.hpp>
#include <kaos/service/text.hpp>
#include <kstd/str_view.hpp>

namespace kaos::debug {

inline constexpr uint8_t kReceiver = 170, kWorker = 80; // LLD-03.6 §4.3

struct Names {
	uint8_t name_size = 0, path_size = 0;
	char name[KAOS_DEBUG_NAME_MAX]{}, path[KAOS_DEBUG_PATH_MAX]{};

	kstd::StrView name_view() const { return {name, name_size}; }
	kstd::StrView path_view() const { return {path, path_size}; }
	void set(kstd::StrView n, kstd::StrView p)
	{
		name_size = path_size = 0;
		for (; name_size < n.size() && name_size < sizeof name; name_size++) {
			name[name_size] = n[name_size];
		}
		for (; path_size < p.size() && path_size < sizeof path; path_size++) {
			path[path_size] = p[path_size];
		}
	}
};

struct Fault {
	uint64_t token = 0, badge = 0;
	uint64_t words[KAOS_KMSG_FAULT_WORDS]{};
	uint64_t when = 0; // ns since boot
};

// What the records say of a team. `domain` is a copy, to close.
struct Known {
	kaos_handle_t domain = 0;
	kaos_koid_t koid = 0;
	Names names;
};
bool known(kaos_koid_t koid, Known& out);

// The team's end, with a report if there is room for one.
void collect(const Fault& fault);

// Text of the heap for the writer, which frees it. False: too many wait; it is freed.
struct Report {
	char* text = nullptr;
	size_t size = 0;
	uint32_t threads = 0, missed = 0, images = 0;
	kaos_koid_t koid = 0;
	Names names;
	uint64_t utc = 0, uptime = 0; // s since 1970, or 0; ns since boot
	bool whole = false;           // the writer adds the last sections, for which there is room
};
void hand_over(const Report& report);
void write_reports(uint64_t argument); // the writer thread
// Into the user's directory; `path` is where. False: there is no volume, or it did not work.
bool to_file(const Report& report, service::Text& path);

} // namespace kaos::debug
