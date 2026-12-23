// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors

#include "src/stdio/fdopen.h"

#include "kaos_layer/file.h"
#include "src/__support/common.h"
#include "src/__support/libc_errno.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

LLVM_LIBC_FUNCTION(::FILE*, fdopen, (int fd, const char* mode))
{
	ErrorOr<File*> file = open_descriptor(fd, mode);
	if (!file) {
		libc_errno = file.error();
		return nullptr;
	}
	return reinterpret_cast<::FILE*>(file.value());
}

} // namespace LIBC_NAMESPACE_DECL
