// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// system.hpp by the kernel's calls.
#include "system.hpp"

#include <cstdio>
#include <cstdlib>
#include <kaos/abi/calls.h>
#include <kaos/abi/status.h>
#include <kaos/abi/syscall.h>

namespace BPrivate {

Deadline deadline_in(bigtime_t timeout)
{
	if (timeout == B_INFINITE_TIMEOUT) {
		return kForEver;
	}
	if (timeout <= 0) {
		return kNotAtAll;
	}
	const auto now = uint64(system_time_nsecs());
	const uint64 more = uint64(timeout) * 1000;
	return uint64(timeout) > (INT64_MAX - now) / 1000 ? kForEver : now + more;
}

bool word_wait(const uint32* word, uint32 expected, Deadline deadline)
{
	return kaos_syscall(KAOS_SYS_ADDR_WAIT, reinterpret_cast<uint64_t>(word), expected, deadline, 0,
	                    0, 0)
	           .status != KAOS_TIMED_OUT;
}
void word_wake_all(const uint32* word)
{
	(void)kaos_syscall(KAOS_SYS_ADDR_WAKE, reinterpret_cast<uint64_t>(word), 0, 0, 0, 0, 0);
}

team_id own_team()
{
	static const team_id team = [] {
		thread_info info; // NOLINT(cppcoreguidelines-pro-type-member-init): filled in
		return get_thread_info(find_thread(nullptr), &info) == B_OK ? info.team : 0;
	}();
	return team;
}

kaos_handle_t signal_create()
{
	const kaos_sysret r = kaos_syscall(KAOS_SYS_SIGNAL_CREATE, 0, 0, 0, 0, 0, 0);
	return r.status == KAOS_OK ? r.r1 : 0;
}
void signal_raise(kaos_handle_t signal, uint64 bits)
{
	(void)kaos_syscall(KAOS_SYS_SIGNAL_RAISE, signal, bits, 0, 0, 0, 0);
}
uint64 signal_wait(kaos_handle_t signal, Deadline deadline)
{
	const kaos_sysret r = kaos_syscall(KAOS_SYS_SIGNAL_WAIT, signal, ~uint64{0}, deadline, 0, 0, 0);
	return r.status == KAOS_OK ? r.r1 : 0;
}

constinit void (*g_report)(const char*) = nullptr;
constinit void (*g_stop)(const char*) = nullptr;

void report(const char* text)
{
	if (g_report != nullptr) {
		g_report(text);
	} else {
		(void)std::fprintf(stderr, "libbe: %s\n", text);
	}
}
void stop(const char* text)
{
	if (g_stop != nullptr) {
		g_stop(text);
		return;
	}
	report(text);
	std::abort();
}

} // namespace BPrivate
