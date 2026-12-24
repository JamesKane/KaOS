// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `file(path)` (LLD-04.5 §4.5): the ref has the capability of hey's own namespace.
#include "hey.hpp"

#include <Entry.h>

namespace hey {

status_t open_ref(const std::string& path, entry_ref& ref)
{
	if (path.find('\0') != std::string::npos) {
		return B_BAD_VALUE;
	}
	const BEntry entry(path.c_str());
	const status_t status = entry.InitCheck();
	if (status != B_OK) {
		return status;
	}
	return entry.Exists() ? entry.GetRef(&ref) : B_ENTRY_NOT_FOUND;
}

} // namespace hey
