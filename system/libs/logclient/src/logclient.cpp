// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/logclient/logclient.hpp>

namespace kaos::log {

namespace {
constexpr uint64_t kLogWait = 10'000'000;
constexpr size_t kLineMax = 2048;
} // namespace

uint32_t open_session(kaos_handle_t slot3, const Caller& me, uint32_t flags, kaos_koid_t team,
                      kstd::StrView name, kaos_handle_t domain, uint64_t until,
                      kaos_handle_t& badge)
{
	name = name.substr(0, KAOS_LOG_NAME_MAX);
	uint64_t status = 0;
	return service::open_session(
	    slot3, me, KAOS_LOG_SESSION,
	    [&] {
		    const auto end = static_cast<uint32_t>(3 + (name.size() + 7) / 8);
		    me.words[end - 1] = 0;
		    me.words[0] = flags;
		    me.words[1] = team;
		    me.words[2] = name.size();
		    __builtin_memcpy(&me.words[3], name.data(), name.size());
		    me.words[end] = domain;
		    return kaos_meta(end + 1, 1);
	    },
	    until, KAOS_REPLY_NOT_READY, status, badge);
}

bool Writer::write(const Caller& me, uint32_t priority, kstd::StrView text)
{
	text = text.substr(0, kLineMax);
	const uint64_t t = service::now(*me.support);
	do {
		const kstd::StrView part = text.substr(0, KAOS_LOG_RECORD_MAX);
		text = text.substr(part.size());
		me.words[0] = priority | uint64_t{part.size()} << KAOS_LOG_LENGTH_SHIFT |
		              (text.empty() ? 0 : uint64_t{KAOS_LOG_MORE}) |
		              uint64_t{lost_} << KAOS_LOG_LOST_SHIFT;
		me.words[1] = t;
		__builtin_memcpy(&me.words[2], part.data(), part.size());
		const auto count = static_cast<uint32_t>(2 + (part.size() + 7) / 8);
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, server_, KAOS_LOG_LOG,
		                                         kaos_meta(count, 0), t + kLogWait, 0);
		if (r.status != KAOS_OK || r.r1 != KAOS_REPLY_DONE) {
			lost_++;
			return false;
		}
		lost_ = 0;
	} while (!text.empty());
	return true;
}

} // namespace kaos::log
