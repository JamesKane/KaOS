// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A `Sched_Context` from its configuration (LLD-02.5 §4.13, §6): the checks of `sched_create`
// and `CONFIGURE`, and the slot's first state. The refill timer is the scheduler's.
#pragma once

#include "slots.hpp"

namespace kaos::core::sched {

// KAOS_OK, INVALID, NO_RIGHTS or UNSUPPORTED. `quantum` gets the quantum to use.
constexpr uint32_t check_config(const kaos_sched_config& c, bool realtime, uint64_t& quantum)
{
	if (c.reserved0 != 0 || c.reserved1[0] != 0 || c.reserved1[1] != 0 || c.isa_need != 0 ||
	    c.class_mask > 1 || c.hint > KAOS_SCHED_HINT_EFFICIENCY ||
	    c.kind > KAOS_SCHED_DEADLINE) { // one core class until P4: bit 0
		return KAOS_INVALID;
	}
	if ((c.kind == KAOS_SCHED_DEADLINE || c.priority >= kRtPrioMin) && !realtime) {
		return KAOS_NO_RIGHTS;
	}
	if (c.kind == KAOS_SCHED_DEADLINE) {
		return KAOS_UNSUPPORTED; // P2
	}
	if (c.deadline_ns != 0 || (c.kind == KAOS_SCHED_TIMESHARE && c.priority > kTsPrioMax) ||
	    (c.kind == KAOS_SCHED_FIXED && c.priority < kFixedPrioMin)) {
		return KAOS_INVALID;
	}
	if ((c.budget_ns == 0) != (c.period_ns == 0)) {
		return KAOS_INVALID;
	}
	if (c.budget_ns != 0 &&
	    (c.budget_ns > c.period_ns || c.period_ns < kPeriodMin || c.budget_ns > kBudgetMax)) {
		return KAOS_INVALID;
	}
	quantum = c.quantum_ns == 0 ? kQuantumDefault : c.quantum_ns;
	if (quantum < kQuantumMin) {
		return KAOS_INVALID;
	}
	if (c.period_ns != 0 && quantum > c.period_ns) {
		quantum = c.period_ns;
	}
	return KAOS_OK;
}

// The body of a new context; the header is create()'s. `c` passed check_config.
inline void context_init(SchedContextSlot& s, const kaos_sched_config& c, uint64_t quantum,
                         uint64_t now_ns, uint16_t home_core)
{
	s.kind = Kind(c.kind);
	s.priority = c.priority;
	s.hint = c.hint;
	s.cflags = c.budget_ns == 0 ? kUnlimited : 0;
	s.weight = s.kind == Kind::Timeshare ? kWeights.w[c.priority] : 0;
	s.quantum_ns = quantum;
	s.budget_ns = c.budget_ns;
	s.period_ns = c.period_ns;
	s.budget = c.budget_ns; // epoch 0
	s.next_refill = c.budget_ns == 0 ? 0 : now_ns + c.period_ns;
	s.ctx_lock = 0;
	s.throttled_head = kNull;
	s.throttled_count = 0;
	s.home_core = home_core;
	s.reserved0 = 0;
	s.refill_expiry = 0;
	s.refill_link = {kNull, kNull, 0};
	s.refill_kind = 0;
	s.bound_threads = 0;
	s.class_mask = c.class_mask;
	s.deadline_ns = 0;
	s.misses = 0;
	s.miss_signal = kNull;
	s.admitted_core = 0;
	s.util_ppm = 0;
	s.throttled_tail = kNull;
	s.release_left = 0;
}

} // namespace kaos::core::sched
