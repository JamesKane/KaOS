// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLVM libc's stdlib/abort_utils.h (LLD-10.2 §4.7).
#ifndef KAOS_LAYER_ABORT_UTILS_H
#define KAOS_LAYER_ABORT_UTILS_H

#include "src/__support/macros/config.h"
#include "system.h"

namespace LIBC_NAMESPACE_DECL {
namespace abort_utils {

[[noreturn]] inline void abort()
{
	kaos_root_abort();
}

} // namespace abort_utils
} // namespace LIBC_NAMESPACE_DECL

#endif // KAOS_LAYER_ABORT_UTILS_H
