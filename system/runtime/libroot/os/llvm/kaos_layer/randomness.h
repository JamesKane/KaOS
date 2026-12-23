// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The seed of LLVM libc's hash tables (LLD-10.1 §4.10).
#ifndef KAOS_LAYER_RANDOMNESS_H
#define KAOS_LAYER_RANDOMNESS_H

#include "src/__support/macros/config.h"
#include "system.h"

namespace LIBC_NAMESPACE_DECL {
namespace kaos_layer {

inline void fill_random(void* out, size_t size)
{
	kaos_root_random(out, size);
}

} // namespace kaos_layer
} // namespace LIBC_NAMESPACE_DECL

#endif // KAOS_LAYER_RANDOMNESS_H
