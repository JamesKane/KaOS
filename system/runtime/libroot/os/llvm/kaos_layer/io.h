// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLVM libc's OSUtil/io.h (LLD-10.1 §4.2).
#ifndef KAOS_LAYER_IO_H
#define KAOS_LAYER_IO_H

#include "src/__support/CPP/string_view.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

void write_to_stderr(cpp::string_view message);

} // namespace LIBC_NAMESPACE_DECL

#endif // KAOS_LAYER_IO_H
