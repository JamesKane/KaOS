// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLVM libc's threads/identifier.h: a lock names its owner by koid, which the thread control block
// holds (LLD-10.5 §3.2).
#ifndef KAOS_LAYER_IDENTIFIER_H
#define KAOS_LAYER_IDENTIFIER_H

#include "hdr/types/pid_t.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {
namespace internal {

inline pid_t gettid()
{
	pid_t koid;
	__asm__("ld %0, -48(tp)" : "=r"(koid));
	return koid;
}

} // namespace internal
} // namespace LIBC_NAMESPACE_DECL

#endif // KAOS_LAYER_IDENTIFIER_H
