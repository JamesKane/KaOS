// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Asking the registrar's lookup endpoint (LLD-03.4 §3.1, §5). No libroot and no heap:
// runtime_loader and libroot ask too. While the registrar starts again a call waits for it.
#pragma once

#include <kaos/abi/types.h>
#include <kaos/caller.hpp>
#include <kaos/lookup/protocol.h>

namespace kaos::registrar {

struct Found {
	kaos_handle_t badge = 0; // the caller's to close
	uint32_t kind = 0;       // KAOS_LOOKUP_KIND_*
	uint64_t generation = 0; // another one: the service has started again
};

// Each gives a KAOS_LOOKUP_* reply tag. `slot5` is the team's KAOS_SLOT_LOOKUP.
//
// `name` is a service's signature. `wait_ms` counts from the call on, up to KAOS_LOOKUP_WAIT_MAX,
// also over a restart of the registrar; 0: what is ready now.
uint32_t lookup(const Caller& me, kaos_handle_t slot5, const char* name, uint32_t length,
                uint32_t wait_ms, Found& out);

// What slot 1 is for, in a team that has nothing there (a spawned one), or after a restart.
uint32_t messenger(const Caller& me, kaos_handle_t slot5, uint32_t wait_ms, kaos_handle_t& badge);

// A Sched_Context for the caller's own thread, with BIND and INSPECT (LLD-03.6 §4.4). `thread`
// needs GRANT.
uint32_t rt_context(const Caller& me, kaos_handle_t slot5, kaos_handle_t thread, uint8_t priority,
                    uint32_t budget_us, uint32_t period_us, uint32_t wait_ms,
                    kaos_handle_t& context);

} // namespace kaos::registrar
