// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/lookup/lookup.hpp>
#include <kaos/service/call.hpp>

namespace kaos::registrar {

namespace {

constexpr uint64_t kMs = 1'000'000;

// `write` fills the words before each try. After an answer the words are the reply's.
template <class Write>
uint32_t ask(const Caller& me, kaos_handle_t slot5, uint64_t tag, uint32_t wait_ms, Write write)
{
	const uint64_t begin = service::now(*me.support), until = begin + wait_ms * kMs;
	for (;;) {
		const uint64_t t = service::now(*me.support);
		const uint64_t left = t < until ? (until - t + kMs - 1) / kMs : 0; // never early
		// The kernel's deadline is for a registrar that takes no call. One that has taken it
		// answers by itself; it may be late by a little.
		const kaos_sysret r =
		    kaos_syscall_short(KAOS_SYS_IPC_CALL, slot5, tag, write(static_cast<uint32_t>(left)),
			                   until + service::kNotReadyWait, 0);
		uint64_t pause = 0;
		if (r.status == KAOS_OK && r.r1 == KAOS_LOOKUP_NOT_READY) {
			pause = service::kNotReadyWait;
		} else if (r.status == KAOS_BUSY || r.status == KAOS_CANCELED) {
			pause = service::kBusyWait; // it ended with the call
		} else if (r.status == KAOS_TIMED_OUT) {
			return KAOS_LOOKUP_TIMED_OUT;
		} else if (r.status == KAOS_NO_MEMORY) {
			return KAOS_LOOKUP_NO_MEMORY;
		} else if (r.status != KAOS_OK) {
			return KAOS_LOOKUP_NOT_ALLOWED; // no slot 5, or its badge is void
		} else {
			return static_cast<uint32_t>(r.r1);
		}
		const uint64_t after = service::now(*me.support) + pause;
		if (after >= until) {
			return r.status == KAOS_OK ? uint32_t{KAOS_LOOKUP_NOT_READY}
			                           : uint32_t{KAOS_LOOKUP_TIMED_OUT};
		}
		service::sleep_until(after);
	}
}

} // namespace

uint32_t lookup(const Caller& me, kaos_handle_t slot5, const char* name, uint32_t length,
                uint32_t wait_ms, Found& out)
{
	out = {};
	if (length == 0 || length > KAOS_LOOKUP_NAME_MAX) {
		return KAOS_LOOKUP_BAD_REQUEST;
	}
	wait_ms = wait_ms < KAOS_LOOKUP_WAIT_MAX ? wait_ms : uint32_t{KAOS_LOOKUP_WAIT_MAX};
	const uint32_t tag = ask(me, slot5, KAOS_LOOKUP_LOOKUP, wait_ms, [&](uint32_t left) {
		me.words[0] = left;
		me.words[1] = length;
		me.words[1 + (length + 7) / 8] = 0;
		__builtin_memcpy(&me.words[2], name, length);
		return kaos_meta(2 + (length + 7) / 8, 0);
	});
	if (tag == KAOS_LOOKUP_DONE) {
		out.kind = static_cast<uint32_t>(me.words[0]);
		out.generation = me.words[1];
		out.badge = me.words[2];
	}
	return tag;
}

uint32_t messenger(const Caller& me, kaos_handle_t slot5, uint32_t wait_ms, kaos_handle_t& badge)
{
	const uint32_t tag = ask(me, slot5, KAOS_LOOKUP_MESSENGER, wait_ms,
	                         [](uint32_t /*left*/) { return kaos_meta(0, 0); });
	badge = tag == KAOS_LOOKUP_DONE ? me.words[0] : 0;
	return tag;
}

uint32_t rt_context(const Caller& me, kaos_handle_t slot5, kaos_handle_t thread, uint8_t priority,
                    uint32_t budget_us, uint32_t period_us, uint32_t wait_ms,
                    kaos_handle_t& context)
{
	const uint32_t tag = ask(me, slot5, KAOS_LOOKUP_RT_CONTEXT, wait_ms, [&](uint32_t /*left*/) {
		me.words[0] = priority;
		me.words[1] = budget_us;
		me.words[2] = period_us;
		me.words[3] = thread;
		return kaos_meta(4, 1);
	});
	context = tag == KAOS_LOOKUP_DONE ? me.words[0] : 0;
	return tag;
}

} // namespace kaos::registrar
