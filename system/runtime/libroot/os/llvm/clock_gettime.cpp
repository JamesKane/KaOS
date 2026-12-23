// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors

#include "src/__support/time/clock_gettime.h"

#include "kaos_layer/system.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {
namespace internal {

ErrorOr<int> clock_gettime(clockid_t clock, timespec* out)
{
	int r = kaos_root_clock_gettime(clock, out);
	if (r < 0) {
		return cpp::unexpected(r);
	}
	return 0;
}

} // namespace internal
} // namespace LIBC_NAMESPACE_DECL
