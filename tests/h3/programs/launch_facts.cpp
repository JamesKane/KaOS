// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// How the program was started, for libbe's way to the registrar.
#include "../../../system/kits/app/roster/link.hpp"
#include "../../../system/kits/app/transport/kernel.hpp"

#include <kaos/service/service.hpp>

namespace BPrivate {

using kaos::service::self;

const LaunchFacts& launch_facts()
{
	static const LaunchFacts facts = [] {
		const kaos::Startup& block = self().startup;
		LaunchFacts f{.registrar = block.slot(KAOS_SLOT_REGISTRAR),
		              .lookup = block.slot(KAOS_SLOT_LOOKUP),
		              .flags = block.header().launch_flags,
		              .argv = {}};
		for (uint32_t i = 0; i < block.header().argc; i++) {
			f.argv.push_back(block.argument(i));
		}
		return f;
	}();
	return facts;
}
std::string launch_directory()
{
	const char* const path = self().startup.string(self().startup.header().cwd_path);
	return path == nullptr ? "" : path;
}
kaos::Caller launch_caller()
{
	return {.words = message_words(), .support = self().support};
}

} // namespace BPrivate
