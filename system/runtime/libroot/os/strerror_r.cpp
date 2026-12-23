// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors

#include "errors.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

// POSIX's: an error number, not errno, and always a text of some kind when there is room for one.
extern "C" int strerror_r(int error, char* text, size_t room) noexcept
{
	const char* known = kaos_root_error_text(error);
	int length = known != nullptr ? snprintf(text, room, "%s", known)
	                              : snprintf(text, room, "Unknown error %d", error);
	if (length < 0 || static_cast<size_t>(length) >= room) {
		return ERANGE;
	}
	return known != nullptr ? 0 : EINVAL;
}
