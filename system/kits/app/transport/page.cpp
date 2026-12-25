// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the transport takes from libroot: the calling thread's message page and the team's Domain.
// And what the Storage Kit takes: the team's namespace of files, the support page, and
// the working directory.
#include "../../storage/private/storage.hpp"
#include "kernel.hpp"

#include <cerrno>
#include <kaos/startup.h>
#include <kaos/tcb.h>
#include <unistd.h>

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
kaos_handle_t own_thread()
{
	return kaos_this_tcb()->thread;
}
kaos::fs::Namespace* storage_names()
{
	// libroot's, which has the working directory's and every descriptor's numbers from it.
	return static_cast<kaos::fs::Namespace*>(__kaos_namespace(sizeof(kaos::fs::Namespace)));
}
const kaos_support_page* storage_support()
{
	return static_cast<const kaos_support_page*>(kaos_this_tcb()->support);
}
status_t storage_working_directory(char* path, size_t size)
{
	return ::getcwd(path, size) != nullptr ? B_OK : errno;
}

} // namespace BPrivate

// For the file protocol's client, which maps its rings (kaos/service/shared.hpp).
namespace kaos::service {

kaos_handle_t own_domain()
{
	return BPrivate::own_domain();
}

} // namespace kaos::service
