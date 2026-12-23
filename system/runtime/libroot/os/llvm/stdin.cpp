// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors

#include "src/stdio/stdin.h"

#include "hdr/types/FILE.h"
#include "kaos_layer/file.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

namespace {

uint8_t sBuffer[DescriptorFile::kBufferSize];
[[clang::require_constant_initialization]] DescriptorFile
    sStdIn(0, sBuffer, sizeof(sBuffer), _IOFBF, false, File::ModeFlags(File::OpenMode::READ));

} // namespace

LLVM_LIBC_VARIABLE(FILE*, stdin) = reinterpret_cast<FILE*>(&sStdIn);

} // namespace LIBC_NAMESPACE_DECL
