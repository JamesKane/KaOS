// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors

#include "src/__support/OSUtil/exit.h"

#include "kaos_layer/system.h"

namespace LIBC_NAMESPACE_DECL {
namespace internal {

[[noreturn]] void exit(int status)
{
	kaos_root_exit(status);
}

} // namespace internal
} // namespace LIBC_NAMESPACE_DECL
