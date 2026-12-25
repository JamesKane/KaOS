// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What libbe takes from the startup block and from libroot, for the way to the registrar.
#include "../../storage/private/storage.hpp"
#include "../transport/kernel.hpp"
#include "link.hpp"

#include <climits>
#include <kaos/startup.h>

namespace BPrivate {

const LaunchFacts& launch_facts()
{
	static const LaunchFacts facts = [] {
		const auto* const block = static_cast<const std::byte*>(__kaos_startup());
		const auto* const h = reinterpret_cast<const kaos_startup_header*>(block);
		const auto* const slots = reinterpret_cast<const kaos_startup_slot*>(block + h->slots_off);
		LaunchFacts f;
		f.registrar = slots[KAOS_SLOT_REGISTRAR].handle;
		f.lookup = slots[KAOS_SLOT_LOOKUP].handle;
		f.flags = h->launch_flags;
		const auto* const argv = reinterpret_cast<const uint32_t*>(block + h->argv_off);
		for (uint32_t i = 0; i < h->argc; i++) {
			f.argv.push_back(reinterpret_cast<const char*>(block + argv[i]));
		}
		return f;
	}();
	return facts;
}
std::string launch_directory()
{
	char path[PATH_MAX];
	return storage_working_directory(path, sizeof path) == B_OK ? path : "";
}
kaos::Caller launch_caller()
{
	return {.words = message_words(), .support = storage_support()};
}

} // namespace BPrivate
