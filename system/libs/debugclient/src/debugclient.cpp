// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/debugclient/debugclient.hpp>

namespace kaos::debug {

uint32_t open_session(kaos_handle_t slot12, const Caller& me, uint32_t flags, kaos_koid_t team,
                      kstd::StrView name, kstd::StrView path, kaos_handle_t domain, uint64_t until,
                      kaos_handle_t& badge)
{
	name = name.substr(0, KAOS_DEBUG_NAME_MAX);
	if (path.size() > KAOS_DEBUG_PATH_MAX) { // its end says more
		path = path.substr(path.size() - KAOS_DEBUG_PATH_MAX);
	}
	uint64_t status = 0;
	return service::open_session(
	    slot12, me, KAOS_DEBUG_SESSION,
	    [&] {
		    uint64_t* const w = me.words;
		    for (uint32_t i = 0; i < KAOS_DEBUG_SESSION_WORDS; i++) {
			    w[i] = 0;
		    }
		    w[0] = flags;
		    w[1] = team;
		    w[2] = name.size() | uint64_t{path.size()} << 32;
		    __builtin_memcpy(&w[KAOS_DEBUG_NAME_WORD], name.data(), name.size());
		    __builtin_memcpy(&w[KAOS_DEBUG_PATH_WORD], path.data(), path.size());
		    w[KAOS_DEBUG_SESSION_WORDS - 1] = domain;
		    return kaos_meta(KAOS_DEBUG_SESSION_WORDS, 1);
	    },
	    until, KAOS_REPLY_NOT_READY, status, badge);
}

} // namespace kaos::debug
