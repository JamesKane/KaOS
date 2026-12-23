// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors

#include "src/stdio/stderr.h"

#include "hdr/types/FILE.h"
#include "kaos_layer/file.h"
#include "src/__support/common.h"
#include "src/__support/macros/config.h"

namespace LIBC_NAMESPACE_DECL {

namespace {

[[clang::require_constant_initialization]] DescriptorFile
    sStdErr(2, nullptr, 0, _IONBF, false, File::ModeFlags(File::OpenMode::WRITE));

} // namespace

LLVM_LIBC_VARIABLE(FILE*, stderr) = reinterpret_cast<FILE*>(&sStdErr);

} // namespace LIBC_NAMESPACE_DECL
