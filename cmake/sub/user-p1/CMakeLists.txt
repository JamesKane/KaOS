# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The `user-p1` sub-build (LLD-12.6 §4.1, §4.2): P1's freestanding test programs, built with
# toolchain-rv64-p1user.cmake into static ELFs that the `images` sub-build packs into bootfs.
# The programs arrive with M5 (tests/qemu/programs).
cmake_minimum_required(VERSION 3.28)
project(KaOS-user-p1 LANGUAGES C CXX ASM)

if(NOT KAOS_SRC)
  message(FATAL_ERROR "The user-p1 sub-build is driven by the top-level CMakeLists.txt (KAOS_SRC unset)")
endif()
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
add_compile_options(-ffile-prefix-map=${CMAKE_BINARY_DIR}=/kaos-build)
enable_testing()

if(EXISTS ${KAOS_SRC}/tests/qemu/programs/CMakeLists.txt)
  add_subdirectory(${KAOS_SRC}/tests/qemu/programs ${CMAKE_BINARY_DIR}/programs)
endif()
add_subdirectory(${KAOS_SRC}/system/servers/init ${CMAKE_BINARY_DIR}/init)
