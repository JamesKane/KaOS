// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Stands in for the registrar: keeps badges by a number, and hands them to who asks. The calls are
// those of tests/h3/programs/messages.hpp.
#pragma once

#include "../../h3/programs/messages.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <kaos/abi/calls.h>
#include <kaos/abi/ipc.h>
#include <kaos/abi/status.h>
#include <kaos/abi/syscall.h>
#include <kaos/service/protocol.h>
#include <kaos/startup.hpp>
#include <map>
#include <unistd.h>

extern "C" const void* __kaos_startup(void);

namespace broker {

// A line at once: others write too.
[[gnu::format(printf, 1, 2)]] inline void line(const char* format, ...)
{
	char text[400];
	va_list args;
	va_start(args, format);
	const int size = std::vsnprintf(text, sizeof text, format, args);
	va_end(args);
	(void)write(STDOUT_FILENO, text, size < int(sizeof text) ? size_t(size) : sizeof text - 1);
}

inline const kaos_startup_header& startup()
{
	return *static_cast<const kaos_startup_header*>(__kaos_startup());
}
inline const char* string(uint32_t offset)
{
	return reinterpret_cast<const char*>(&startup()) + offset;
}
// The first grant whose name begins so.
inline kaos_handle_t grant(const char* name)
{
	const auto* const slots = reinterpret_cast<const kaos_startup_slot*>(
	    reinterpret_cast<const char*>(&startup()) + startup().slots_off);
	for (uint32_t i = 0; i < startup().slot_count; i++) {
		if (slots[i].name != 0 &&
		    std::strncmp(string(slots[i].name), name, std::strlen(name)) == 0) {
			return slots[i].handle;
		}
	}
	line("broker: there is no grant %s\n", name);
	std::exit(3);
}
inline kaos_handle_t own_domain()
{
	return reinterpret_cast<const kaos_startup_slot*>(reinterpret_cast<const char*>(&startup()) +
	                                                  startup().slots_off)[KAOS_SLOT_DOMAIN]
	    .handle;
}
inline kaos_handle_t badge() // to call the broker
{
	return grant("service:");
}

inline uint64_t* words()
{
	return reinterpret_cast<uint64_t*>(startup().msg_page); // the first thread's
}
[[noreturn]] inline void serve()
{
	using namespace messages;
	const kaos_handle_t endpoint = grant("service");
	uint64_t* const page = words();
	std::map<uint64_t, kaos_handle_t> badges;
	std::multimap<uint64_t, uint64_t> asked; // key: token
	(void)kaos_syscall_short(KAOS_SYS_IPC_CALL, grant("init"), KAOS_INIT_READY, kaos_meta(0, 0), 0,
	                         0);
	const auto reply = [&](uint64_t token, kaos_handle_t with) {
		page[0] = with;
		(void)kaos_syscall(KAOS_SYS_IPC_REPLY, token, 0, with == 0 ? 0 : kaos_meta(1, 1), 0, 0, 0);
	};
	for (;;) {
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_RECV, endpoint, 0, 0, 0, 0);
		if (r.status != KAOS_OK || kaos_meta_from_kernel(r.r2) != 0) {
			continue;
		}
		const uint64_t key = page[0];
		if (r.r1 == kPut) {
			const kaos_handle_t badge = page[1];
			badges[key] = badge;
			reply(r.r4, 0);
			for (auto [at, end] = asked.equal_range(key); at != end; at = asked.erase(at)) {
				reply(at->second, badge);
			}
		} else if (r.r1 == kForget) {
			(void)kaos_syscall(KAOS_SYS_CAP_CLOSE, badges[key], 0, 0, 0, 0, 0);
			badges.erase(key);
			reply(r.r4, 0);
		} else if (r.r1 == kFailed) {
			line("messages: selftest=FAIL\n");
			reply(r.r4, 0);
		} else if (const auto known = badges.find(key); known != badges.end()) {
			reply(r.r4, known->second);
		} else {
			asked.emplace(key, r.r4);
		}
	}
}

// The others' side.
inline void put(uint64_t key, kaos_handle_t badge_for_it)
{
	uint64_t* const page = words();
	page[0] = key;
	page[1] = badge_for_it;
	(void)kaos_syscall_short(KAOS_SYS_IPC_CALL, badge(), messages::kPut, kaos_meta(2, 1), 0, 0);
}
inline kaos_handle_t get(uint64_t key)
{
	uint64_t* const page = words();
	page[0] = key;
	const kaos_sysret r =
	    kaos_syscall_short(KAOS_SYS_IPC_CALL, badge(), messages::kGet, kaos_meta(1, 0), 0, 0);
	return r.status == KAOS_OK ? page[0] : 0;
}
inline void forget(uint64_t key)
{
	words()[0] = key;
	(void)kaos_syscall_short(KAOS_SYS_IPC_CALL, badge(), messages::kForget, kaos_meta(1, 0), 0, 0);
}

} // namespace broker
