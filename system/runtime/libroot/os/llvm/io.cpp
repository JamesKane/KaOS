// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors

#include "kaos_layer/io.h"

#include "kaos_layer/system.h"

namespace LIBC_NAMESPACE_DECL {

void write_to_stderr(cpp::string_view message)
{
	while (!message.empty()) {
		int64_t n = kaos_root_write(2, message.data(), message.size());
		if (n <= 0) {
			return;
		}
		message.remove_prefix(static_cast<size_t>(n));
	}
}

} // namespace LIBC_NAMESPACE_DECL
