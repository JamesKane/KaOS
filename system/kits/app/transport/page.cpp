// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the transport takes from libroot: the calling thread's message page and the team's Domain.
#include "kernel.hpp"

#include <kaos/startup.h>
#include <kaos/tcb.h>

namespace BPrivate {

uint64* message_words()
{
	return static_cast<uint64*>(kaos_this_tcb()->msg_page);
}
kaos_handle_t own_domain()
{
	static const kaos_handle_t domain = [] {
		const auto* const header = static_cast<const kaos_startup_header*>(__kaos_startup());
		return reinterpret_cast<const kaos_startup_slot*>(
		           reinterpret_cast<const std::byte*>(header) + header->slots_off)[KAOS_SLOT_DOMAIN]
		    .handle;
	}();
	return domain;
}

} // namespace BPrivate
