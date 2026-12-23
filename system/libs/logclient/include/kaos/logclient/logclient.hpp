// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// syslog_daemon's client, for launchers and libroot (LLD-03.7 §5). No libroot and no heap.
#pragma once

#include <kaos/logclient/protocol.h>
#include <kaos/service/call.hpp>
#include <kstd/str_view.hpp>

namespace kaos::log {

// For the new team `team`, whose `domain`, with INSPECT and GRANT, is the proof. KAOS_REPLY_*;
// what cannot be reached until `until` is NOT_READY.
uint32_t open_session(kaos_handle_t slot3, const Caller& me, uint32_t flags, kaos_koid_t team,
                      kstd::StrView name, kaos_handle_t domain, uint64_t until,
                      kaos_handle_t& badge);

// One line, in as many records as it takes. It waits 10 ms at most to be taken; what is lost goes
// into the count of the next one.
class Writer
{
  public:
	explicit constexpr Writer(kaos_handle_t slot3 = 0) : server_(slot3) {}
	bool write(const Caller& me, uint32_t priority, kstd::StrView text); // facility | level

  private:
	kaos_handle_t server_;
	uint32_t lost_ = 0;
};

} // namespace kaos::log
