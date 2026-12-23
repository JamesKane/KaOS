// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// debug_server's client, for launchers (LLD-03.7 §3.1, §5). No libroot and no heap.
#pragma once

#include <kaos/debugclient/protocol.h>
#include <kaos/logclient/protocol.h>
#include <kaos/service/call.hpp>
#include <kstd/str_view.hpp>

namespace kaos::debug {

// The badge for the team's faults and its slot 12. `domain`, the team's, has MANAGE, INSPECT,
// DEBUG, KILL and GRANT. KAOS_REPLY_*; what cannot be reached until `until` is NOT_READY.
uint32_t open_session(kaos_handle_t slot12, const Caller& me, uint32_t flags, kaos_koid_t team,
                      kstd::StrView name, kstd::StrView path, kaos_handle_t domain, uint64_t until,
                      kaos_handle_t& badge);

} // namespace kaos::debug
