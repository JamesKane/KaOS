# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# Host toolchain (LLD-12.6 §4.2): the pinned stock LLVM, by absolute path, never whatever
# clang comes first on PATH.
set(KAOS_LLVM_ROOT "/usr" CACHE PATH "Root of the pinned LLVM install (tools/versions.txt)")
set(CMAKE_C_COMPILER "${KAOS_LLVM_ROOT}/bin/clang")
set(CMAKE_CXX_COMPILER "${KAOS_LLVM_ROOT}/bin/clang++")
set(CMAKE_ASM_COMPILER "${KAOS_LLVM_ROOT}/bin/clang")
set(CMAKE_AR "${KAOS_LLVM_ROOT}/bin/llvm-ar")
set(CMAKE_RANLIB "${KAOS_LLVM_ROOT}/bin/llvm-ranlib")
