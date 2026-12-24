// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel's side of caps.hpp (LLD-04.1 §4.5).
#include "caps.hpp"

#include <kaos/abi/calls.h>
#include <kaos/abi/status.h>
#include <kaos/abi/structs.h>
#include <kaos/abi/syscall.h>

namespace BPrivate {

// With the rights that it has, which the kernel wants to be told.
status_t copy_handle(kaos_handle_t handle, kaos_handle_t& copy)
{
	kaos_cap_info info{};
	kaos_sysret r =
	    kaos_syscall(KAOS_SYS_CAP_INFO, handle, reinterpret_cast<uint64_t>(&info), 0, 0, 0, 0);
	if (r.status == KAOS_OK) {
		r = kaos_syscall(KAOS_SYS_CAP_COPY, handle, info.rights, 0, 0, 0, 0);
	}
	switch (r.status) {
	case KAOS_OK:
		copy = r.r1;
		return B_OK;
	case KAOS_NO_RIGHTS:
		return B_PERMISSION_DENIED;
	case KAOS_NO_MEMORY:
		return B_NO_MEMORY;
	default:
		return B_BAD_VALUE;
	}
}
void close_handle(kaos_handle_t handle)
{
	(void)kaos_syscall(KAOS_SYS_CAP_CLOSE, handle, 0, 0, 0, 0, 0);
}

} // namespace BPrivate
