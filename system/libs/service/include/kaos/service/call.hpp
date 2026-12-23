// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What every library below libroot needs for its calls: the system call, the calling thread's
// page, the clock, and a call that waits for a server that is not ready yet.
#pragma once

#include <kaos/abi/calls.h>
#include <kaos/abi/ipc.h>
#include <kaos/abi/status.h>
#include <kaos/abi/syscall.h>
#include <kaos/caller.hpp>

#if defined(KAOS_KCALL_HOOK) // a test's: true makes the call answer NO_MEMORY
bool kaos_kcall_fails(uint64_t number);
#endif

namespace kaos::service {

inline kaos_sysret kcall(uint64_t number, uint64_t a0 = 0, uint64_t a1 = 0, uint64_t a2 = 0,
                         uint64_t a3 = 0, uint64_t a4 = 0, uint64_t a5 = 0)
{
#if defined(KAOS_KCALL_HOOK)
	if (kaos_kcall_fails(number)) {
		kaos_sysret r{};
		r.status = KAOS_NO_MEMORY;
		return r;
	}
#endif
	return kaos_syscall(number, a0, a1, a2, a3, a4, a5);
}

inline void close(kaos_handle_t& h)
{
	if (h != 0) {
		(void)kcall(KAOS_SYS_CAP_CLOSE, h);
		h = 0;
	}
}

inline uint64_t now(const kaos_support_page& support)
{
	return kaos_ticks_to_ns(&support, kaos_rdtime());
}

inline void sleep_until(uint64_t when)
{
	const uint32_t word = 0;
	(void)kcall(KAOS_SYS_ADDR_WAIT, reinterpret_cast<uint64_t>(&word), 0, when);
}

inline constexpr uint64_t kNotReadyWait = 100'000'000, kBusyWait = 10'000'000;
inline constexpr uint32_t kBusyTries = 5;

// SESSION at syslog_daemon or debug_server (LLD-03.2 §4.4): `write` fills the words, which a reply
// replaces, and gives the meta word. The reply's tag is one of KAOS_REPLY_*, and `status` the
// kernel's. All of it is over at `until`, unless the server has taken the call and hangs.
template <class Write>
uint32_t open_session(kaos_handle_t server, const Caller& me, uint64_t tag, Write write,
                      uint64_t until, uint32_t not_ready, uint64_t& status, kaos_handle_t& badge)
{
	badge = 0;
	for (uint32_t busy = 0;;) {
		const uint64_t meta = write();
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, server, tag, meta, until, 0);
		status = r.status;
		uint64_t wait = 0;
		if (r.status == KAOS_BUSY && busy < kBusyTries) {
			busy++;
			wait = kBusyWait;
		} else if (r.status == KAOS_CANCELED && busy < kBusyTries) {
			busy++; // the server ended with it
		} else if (r.status == KAOS_OK && r.r1 == not_ready) {
			wait = kNotReadyWait;
		} else if (r.status != KAOS_OK) {
			return not_ready;
		} else {
			const uint32_t words = kaos_meta_words(r.r2);
			if (kaos_meta_recv_caps(r.r2) != 0) {
				badge = me.words[words - 1];
			}
			return static_cast<uint32_t>(r.r1);
		}
		const uint64_t t = now(*me.support);
		if (t + wait >= until) {
			status = KAOS_TIMED_OUT;
			return not_ready;
		}
		if (wait != 0) {
			sleep_until(t + wait);
		}
	}
}

} // namespace kaos::service
