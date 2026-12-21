# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The `kernel-rv64` sub-build (LLD-12.6 §4.1, §4.4): the kernel's debug and release images,
# built with toolchain-rv64-kernel.cmake: the header probe on the toolchain itself (§4.3), the
# boot-facts archive, and kernel/CMakeLists.txt's images and their checks.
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

# The devicetree reader and boot facts (LLD-01.6), built with the kernel's flags: the same
# sources the host tests run, linked into the kernel (kernel_main parses the devicetree). A test
# also checks that the archive alone needs nothing the kernel will not define.
add_library(kaos_boot_facts STATIC
  ${KAOS_SRC}/lib/fdt/src/fdt.cpp
  ${KAOS_SRC}/kernel/crucible/rv64/facts/isa.cpp
  ${KAOS_SRC}/kernel/crucible/rv64/facts/parse.cpp
  ${KAOS_SRC}/kernel/crucible/rv64/facts/report.cpp)
target_include_directories(kaos_boot_facts PRIVATE
  ${KAOS_SRC}/lib/fdt/include ${KAOS_SRC}/kernel/include ${KAOS_SRC}/kernel/crucible/rv64)
target_compile_options(kaos_boot_facts PRIVATE -O1)
target_compile_definitions(kaos_boot_facts PRIVATE KAOS_DEBUG=1)
add_test(NAME kernel.facts-undefined
  COMMAND ${CMAKE_COMMAND} -DNM=${CMAKE_NM} -DLIB=$<TARGET_FILE:kaos_boot_facts>
          -P ${KAOS_SRC}/cmake/check-undefined.cmake)
set_tests_properties(kernel.facts-undefined PROPERTIES LABELS check)

if(EXISTS ${KAOS_SRC}/kernel/CMakeLists.txt)
  add_subdirectory(${KAOS_SRC}/kernel ${CMAKE_BINARY_DIR}/kernel)
endif()
