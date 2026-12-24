// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "caps.hpp"

namespace BPrivate {

Counted::~Counted() = default;
Cap::~Cap() = default;
CapSet::~CapSet() = default;

SharedHandle::~SharedHandle()
{
	if (const kaos_handle_t handle = take(); handle != 0) {
		close_handle(handle);
	}
}
kaos_handle_t SharedHandle::take()
{
	if (among_ != nullptr) {
		std::exchange(among_, nullptr)->fetch_sub(1, std::memory_order_relaxed);
	}
	return std::exchange(handle_, 0);
}

} // namespace BPrivate
