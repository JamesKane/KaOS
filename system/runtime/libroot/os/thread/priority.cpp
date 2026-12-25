// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "priority.hpp"

#include <OS.h>

namespace kaos::root {

namespace {

constinit Lock g_lock; // over the shared ones. Innermost
constinit kaos_handle_t g_shared[priority::kSharedMost + 1];

// The first thread's, slot 7. A server's that runs in the system band is for all its threads: no
// BeOS priority leads there.
struct First {
	int32_t priority = priority::kNormal;
	bool shared = true;
};
constinit First g_first;

// Without the registrar there is nothing above 99 (LLD-03.6 §4.4).
int32_t possible(int32_t priority)
{
	return priority > priority::kMostFixed ? priority::kMostFixed : priority;
}

} // namespace

void priorities_start()
{
	kaos_sched_config c{};
	if (call(KAOS_SYS_SCHED, KAOS_SCHED_OP_INFO, g_team.startup.slot(KAOS_SLOT_SCHED), to_word(&c))
	        .status != KAOS_OK) {
		return;
	}
	g_first.priority = priority::back(c.priority);
	g_first.shared = c.kind == KAOS_SCHED_TIMESHARE || c.priority >= priority::kSystemBand;
}

int32_t first_priority()
{
	return g_first.priority;
}

kaos_handle_t make_context(int32_t priority)
{
	const kaos_sched_config c = priority::config(possible(priority));
	return call(KAOS_SYS_SCHED_CREATE, c.kind, c.priority, c.quantum_ns, c.budget_ns, c.period_ns)
	    .r1;
}

kaos_handle_t context_for(int32_t priority, bool& own)
{
	own = false;
#ifdef KAOS_ROOT_FLAW_ONE_CONTEXT
	return g_team.startup.slot(KAOS_SLOT_SCHED);
#endif
	const int32_t p = possible(priority);
	if (g_first.shared && p == g_first.priority) {
		return g_team.startup.slot(KAOS_SLOT_SCHED);
	}
	if (p > priority::kSharedMost) {
		own = true;
		return make_context(p);
	}
	const Hold l(g_lock);
	if (g_shared[p] == 0) {
		g_shared[p] = make_context(p);
	}
	return g_shared[p];
}

int32_t set_priority(Thread* t, int32_t priority)
{
	const int32_t p = possible(priority);
	if (p != possible(t->priority)) {
		if (t->context != 0 && p > priority::kSharedMost) {
			const kaos_sched_config c = priority::config(p);
			if (call(KAOS_SYS_SCHED, KAOS_SCHED_OP_CONFIGURE, t->context, to_word(&c)).status !=
			    KAOS_OK) {
				return B_NO_MEMORY;
			}
		} else {
			bool own = false;
			const kaos_handle_t context = context_for(p, own);
			if (context == 0) {
				return B_NO_MEMORY;
			}
			const bool bound =
			    call(KAOS_SYS_SCHED, KAOS_SCHED_OP_BIND, t->handle, context).status == KAOS_OK;
			const kaos_handle_t old = bound ? t->context : own ? context : 0;
			(void)call(KAOS_SYS_CAP_CLOSE, old);
			if (!bound) {
				return B_BAD_THREAD_ID; // it has ended
			}
			t->context = own ? context : 0;
		}
	}
	t->priority = priority;
	return B_OK;
}

} // namespace kaos::root
