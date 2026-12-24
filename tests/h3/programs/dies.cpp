// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Linked to a driver that is built with KAOS_KCALL_HOOK: its n-th start ends at the system call
// n * KAOS_DIES_CALLS of its loop. That begins KAOS_DIES_LATE_S late, for three ends in a minute
// are a failure. After KAOS_DIES starts it lives.
#include <kaos/devices/block.h>
#include <kaos/service/service.hpp>

namespace {

uint32_t g_left = 0; // calls until the end
uint32_t g_state =
    0; // 0 before the loops; 1 it waits until it is late enough; 2 it counts; 3 it lives

uint32_t start_number()
{
	const kaos::service::Self& self = kaos::service::self();
	const kaos_sysret r = kaos_syscall(KAOS_SYS_VM_MAP, self.startup.slot(KAOS_SLOT_DOMAIN),
	                                   self.named("device"), 0, 1, 0, KAOS_PROT_READ);
	return r.status == KAOS_OK ? reinterpret_cast<const kaos_device_header*>(r.r1)->start_number
	                           : 0;
}

} // namespace

bool kaos_kcall_fails(uint64_t number)
{
	uint32_t before = 0;
	if (number == KAOS_SYS_WAITSET_WAIT && // it is attached; of two threads one does this
	    __atomic_compare_exchange_n(&g_state, &before, 1, false, __ATOMIC_ACQ_REL,
	                                __ATOMIC_ACQUIRE)) {
		const uint32_t n = start_number();
		if (n > KAOS_DIES) {
			__atomic_store_n(&g_state, 3, __ATOMIC_RELEASE);
			return false;
		}
		const kaos_support_page& s = *kaos::service::self().support;
		kaos::service::sleep_until(kaos::service::now(s) +
		                           uint64_t{KAOS_DIES_LATE_S} * 1'000'000'000);
		__atomic_store_n(&g_left, n * KAOS_DIES_CALLS, __ATOMIC_RELAXED);
		__atomic_store_n(&g_state, 2, __ATOMIC_RELEASE);
	}
	if (__atomic_load_n(&g_state, __ATOMIC_ACQUIRE) == 2 &&
	    __atomic_fetch_sub(&g_left, 1, __ATOMIC_RELAXED) == 1) {
		(void)kaos_syscall(KAOS_SYS_DOMAIN_KILL,
		                   kaos::service::self().startup.slot(KAOS_SLOT_DOMAIN), 9, 0, 0, 0, 0);
	}
	return false;
}
