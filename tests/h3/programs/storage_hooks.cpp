// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What libbe's storage classes ask of libroot, for a program that has none.
#include "../../../system/kits/app/transport/kernel.hpp"
#include "../../../system/kits/storage/private/storage.hpp"

#include <cstring>
#include <kaos/service/service.hpp>

namespace BPrivate {

using kaos::service::self;

kaos::fs::Namespace* storage_names()
{
	struct Team {
		kaos::fs::Namespace ns{self().startup.slot(KAOS_SLOT_VFS)};
		status_t loaded = B_OK;
		Team()
		{
			const kaos::Startup& s = self().startup;
			if (s.header().mount_count == 0) {
				loaded = ns.load({.words = message_words(), .support = self().support});
			}
			for (uint32_t i = 0; i < s.header().mount_count; i++) {
				const kaos_startup_mount& m = s.mounts()[i];
				(void)ns.add_mount(s.string(m.path), uint32_t(m.volume), s.slots()[m.slot].handle,
				                   m.rights);
			}
		}
	};
	static Team team;
	return team.loaded == B_OK ? &team.ns : nullptr;
}
const kaos_support_page* storage_support()
{
	return self().support;
}
status_t storage_working_directory(char* path, size_t size)
{
	return strlcpy(path, "/", size) < size ? B_OK : B_NAME_TOO_LONG;
}

} // namespace BPrivate
