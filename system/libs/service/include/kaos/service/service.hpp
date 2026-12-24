// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a server of the system starts from (LLD-03.2 §4.3): the handles that `init` gave it, its
// threads, and its last words to `init`. On KaOS over libroot; on a host over libsys-host, where a
// server is one program with its libraries (LLD-12.2 §4.2).
#pragma once

#include <kaos/service/call.hpp>
#include <kaos/service/protocol.h>
#include <kaos/startup.hpp>
#include <kstd/str_view.hpp>

namespace kaos::service {

struct Self {
	Startup startup;
	const kaos_support_page* support = nullptr;
	kaos_handle_t init = 0, control = 0, endpoint = 0;

	// Of the grants alone: slot 11 is a `bootfs` too, one that cannot become code.
	kaos_handle_t named(const char* name) const
	{
		for (uint32_t i = KAOS_STARTUP_SLOTS_FIXED; i < startup.header().slot_count; i++) {
			const kaos_startup_slot& s = startup.slots()[i];
			if (s.name != 0 && kstd::StrView(startup.string(s.name)) == name) {
				return s.handle;
			}
		}
		return 0;
	}
};
const Self& self();

// The calling thread's.
Caller me();
// One of the levels in LLD-03.6 §4.3.
bool set_priority(uint8_t priority);
// A thread for good, with that priority.
bool spawn(void (*body)(uint64_t), uint64_t argument, uint8_t priority, const char* name);

// This server takes calls now.
void ready();
// The badge of the service with this signature, from `init`: the caller's to close. KAOS_INIT_*;
// NOT_READY also if `init` does not answer.
uint32_t lookup(const Caller& me, const char* signature, uint64_t until, kaos_handle_t& badge);
// Until `init` says STOP. `services`, if any, runs each time that a service got ready or ended.
void wait_for_stop(void (*services)() = nullptr);

// The server; main calls it once all of the above works. Its answer is the exit code.
int service_main();

} // namespace kaos::service
