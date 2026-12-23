// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors

#include "src/stdio/stdout.h"

#include "hdr/types/FILE.h"
#include "kaos_layer/file.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

namespace {

uint8_t sBuffer[DescriptorFile::kBufferSize];
[[clang::require_constant_initialization]] DescriptorFile
    sStdOut(1, sBuffer, sizeof(sBuffer), _IOLBF, false, File::ModeFlags(File::OpenMode::WRITE));

} // namespace

LLVM_LIBC_VARIABLE(FILE*, stdout) = reinterpret_cast<FILE*>(&sStdOut);

} // namespace LIBC_NAMESPACE_DECL
