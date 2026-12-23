# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The `system` sub-build (HLD-12 §4.1): programs and libraries for KaOS, against the sysroot.
cmake_minimum_required(VERSION 3.28)
project(KaOS-system LANGUAGES C CXX ASM)

if(NOT KAOS_SRC)
  message(FATAL_ERROR "The system sub-build is driven by the top-level CMakeLists.txt (KAOS_SRC unset)")
endif()
set(CMAKE_C_STANDARD 17)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
include(${KAOS_SRC}/cmake/KaosCommon.cmake)
enable_testing()
add_subdirectory(${KAOS_SRC}/system/servers ${CMAKE_BINARY_DIR}/servers)
add_subdirectory(${KAOS_SRC}/tests/qemu/kaos ${CMAKE_BINARY_DIR}/tests)
