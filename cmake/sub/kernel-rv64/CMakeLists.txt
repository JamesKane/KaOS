# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The `kernel-rv64` sub-build (LLD-12.6 §4.1, §4.4): the kernel's debug and release images,
# built with toolchain-rv64-kernel.cmake. Until M1 brings kernel sources it holds the checks on
# the toolchain itself: the header probe (§4.3).
cmake_minimum_required(VERSION 3.28)
project(KaOS-kernel LANGUAGES C CXX ASM)

if(NOT KAOS_SRC)
  message(FATAL_ERROR "The kernel-rv64 sub-build is driven by the top-level CMakeLists.txt (KAOS_SRC unset)")
endif()
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
add_compile_options(-ffile-prefix-map=${CMAKE_BINARY_DIR}=/kaos-build)
enable_testing()
include(${KAOS_SRC}/cmake/KaosCommon.cmake)

# The debug flavour's compile line, for tools that compile as the kernel does (the probe).
separate_arguments(kernel_flags UNIX_COMMAND
  "${CMAKE_CXX_FLAGS} -std=c++23 -O1 -DKAOS_DEBUG=1 --target=${CMAKE_CXX_COMPILER_TARGET} -ffile-prefix-map=${CMAKE_BINARY_DIR}=/kaos-build")
list(JOIN kernel_flags "\n" kernel_flags)
file(WRITE ${CMAKE_BINARY_DIR}/kernel-cxx-flags.txt
  "${CMAKE_CXX_COMPILER}\n${CMAKE_LINKER}\n${kernel_flags}\n")

kaos_add_check(check-header-probe
  COMMAND ${Python3_EXECUTABLE} ${KAOS_SRC}/tools/check/check-header-probe
          --flags ${CMAKE_BINARY_DIR}/kernel-cxx-flags.txt --work ${CMAKE_BINARY_DIR}/header-probe
  CONTROL ${Python3_EXECUTABLE} ${KAOS_SRC}/tools/check/check-header-probe
          --flags ${CMAKE_BINARY_DIR}/kernel-cxx-flags.txt --work ${CMAKE_BINARY_DIR}/header-probe --control
  CONTROL_REASON "<vector>|undefined symbol")

if(EXISTS ${KAOS_SRC}/kernel/CMakeLists.txt)
  add_subdirectory(${KAOS_SRC}/kernel ${CMAKE_BINARY_DIR}/kernel)
endif()
