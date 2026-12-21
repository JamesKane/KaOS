# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# Host toolchain (LLD-12.6 §4.2): the pinned stock LLVM, by absolute path, never whatever
# clang comes first on PATH; the pinned LLVM's libc++; -O1 -g by default. KAOS_HOST_SANITIZE
# (applied by the host sub-build) adds the sanitizers.
include(${CMAKE_CURRENT_LIST_DIR}/KaosToolchain.cmake)

set(CMAKE_C_FLAGS_INIT "${KAOS_COMMON_FLAGS} -O1")
set(CMAKE_CXX_FLAGS_INIT "${KAOS_COMMON_FLAGS} -O1 -stdlib=libc++")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-stdlib=libc++")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-stdlib=libc++")
# The flags above are the whole story: no build-type flags on top.
foreach(lang C CXX)
  foreach(type DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    set(CMAKE_${lang}_FLAGS_${type}_INIT "")
  endforeach()
endforeach()
