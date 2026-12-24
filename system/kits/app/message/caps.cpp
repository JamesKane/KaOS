// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "caps.hpp"

namespace BPrivate {

Counted::~Counted() = default;
Cap::~Cap() = default;
CapSet::~CapSet() = default;

SharedHandle::~SharedHandle()
{
	if (handle_ != 0) {
		close_handle(handle_);
	}
}

} // namespace BPrivate
