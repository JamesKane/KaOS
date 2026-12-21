# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# What the three toolchain files share (LLD-12.6 §4.2, §4.12): the pinned LLVM by absolute path
# (never PATH), the flags common to every target, and deterministic archives. Included by
# toolchain-host.cmake, toolchain-rv64-kernel.cmake and toolchain-rv64-p1user.cmake.
include_guard(GLOBAL)

set(KAOS_LLVM_ROOT "/usr" CACHE PATH "Root of the pinned LLVM install (tools/versions.txt)")
if(NOT KAOS_SRC)
  get_filename_component(KAOS_SRC "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
endif()
# try_compile projects re-read the toolchain file: hand them what it reads.
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES
  KAOS_LLVM_ROOT KAOS_SRC KAOS_HEADERS_BOOTSTRAP KERNEL_CXX_HEADERS)

set(CMAKE_C_COMPILER "${KAOS_LLVM_ROOT}/bin/clang")
set(CMAKE_CXX_COMPILER "${KAOS_LLVM_ROOT}/bin/clang++")
set(CMAKE_ASM_COMPILER "${KAOS_LLVM_ROOT}/bin/clang")
set(CMAKE_AR "${KAOS_LLVM_ROOT}/bin/llvm-ar" CACHE FILEPATH "")
set(CMAKE_RANLIB "${KAOS_LLVM_ROOT}/bin/llvm-ranlib" CACHE FILEPATH "")
set(CMAKE_NM "${KAOS_LLVM_ROOT}/bin/llvm-nm" CACHE FILEPATH "")
set(CMAKE_OBJCOPY "${KAOS_LLVM_ROOT}/bin/llvm-objcopy" CACHE FILEPATH "")
set(CMAKE_OBJDUMP "${KAOS_LLVM_ROOT}/bin/llvm-objdump" CACHE FILEPATH "")
set(CMAKE_READELF "${KAOS_LLVM_ROOT}/bin/llvm-readelf" CACHE FILEPATH "")
set(CMAKE_LINKER "${KAOS_LLVM_ROOT}/bin/ld.lld" CACHE FILEPATH "")

# Deterministic archives (§4.12).
foreach(lang C CXX ASM)
  set(CMAKE_${lang}_ARCHIVE_CREATE "<CMAKE_AR> qcD <TARGET> <LINK_FLAGS> <OBJECTS>")
  set(CMAKE_${lang}_ARCHIVE_APPEND "<CMAKE_AR> qD <TARGET> <LINK_FLAGS> <OBJECTS>")
  set(CMAKE_${lang}_ARCHIVE_FINISH "<CMAKE_RANLIB> -D <TARGET>")
endforeach()

# Flags common to every target (§4.2), reproducibility (§4.12). The binary-directory map is
# added by each project, which knows its own build tree.
set(KAOS_COMMON_FLAGS
  "-Wall -Wextra -Werror -Wshadow -Wconversion -Wno-sign-conversion -Wimplicit-fallthrough"
  "-Wthread-safety -Wundef -Wdate-time"
  "-ffile-prefix-map=${KAOS_SRC}=/kaos -fdebug-prefix-map=${KAOS_SRC}=/kaos"
  "-fno-common -g")
list(JOIN KAOS_COMMON_FLAGS " " KAOS_COMMON_FLAGS)
