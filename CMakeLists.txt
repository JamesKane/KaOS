# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# P0 host build: the libraries the spikes S1 and S2 exercise (lib/sync, lib/ring, lib/object),
# the model checker (lib/check) and the model tests. LLD-12.6's superbuild (kernel, images,
# QEMU) replaces this file at M0; the host part keeps this shape as its `host` sub-build.
cmake_minimum_required(VERSION 3.28)
project(KaOS LANGUAGES C CXX ASM)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR CMAKE_CXX_COMPILER_VERSION VERSION_LESS 23)
  message(FATAL_ERROR "KaOS needs the pinned LLVM 23 (got ${CMAKE_CXX_COMPILER_ID} "
                      "${CMAKE_CXX_COMPILER_VERSION} at ${CMAKE_CXX_COMPILER}); see cmake/toolchain-host.cmake")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Flags common to every target (LLD-12.6 §4.2).
add_compile_options(
  -Wall -Wextra -Werror -Wshadow -Wconversion -Wno-sign-conversion -Wimplicit-fallthrough -Wundef
  -fno-common -ffile-prefix-map=${PROJECT_SOURCE_DIR}=/kaos)

set(KAOS_HOST_SANITIZE "" CACHE STRING "Sanitizers for the host build: address;undefined, or thread")
if(KAOS_HOST_SANITIZE)
  list(JOIN KAOS_HOST_SANITIZE "," san)
  add_compile_options(-fsanitize=${san} -fno-omit-frame-pointer -fno-sanitize-recover=all)
  add_link_options(-fsanitize=${san})
endif()

if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
  message(FATAL_ERROR "lib/check has a fiber switch for x86-64 hosts only so far (LLD-02.8 §4.1)")
endif()

enable_testing()
include(cmake/KaosModel.cmake)

# Regime K libraries: header-only templates over a world.
add_library(kaos_abi INTERFACE)
target_include_directories(kaos_abi INTERFACE kernel/include)
add_library(kaos_sync INTERFACE)
target_include_directories(kaos_sync INTERFACE lib/sync/include)
add_library(kaos_ring INTERFACE)
target_include_directories(kaos_ring INTERFACE lib/ring/include)
target_link_libraries(kaos_ring INTERFACE kaos_sync kaos_abi)
add_library(kaos_object INTERFACE)
target_include_directories(kaos_object INTERFACE lib/object/include)
target_link_libraries(kaos_object INTERFACE kaos_sync)

# Regime H: the checker.
add_library(kaos_check STATIC
  lib/check/src/checker.cpp lib/check/src/fiber.cpp lib/check/src/fingerprint_set.cpp
  lib/check/src/fiber_x86_64.S)
target_include_directories(kaos_check PUBLIC lib/check/include)
target_link_libraries(kaos_check PUBLIC kaos_sync)

# The checker's own tests (LLD-02.8 §8.3): fibers, the visited set, replay; and determinism.
add_executable(check_unit lib/check/tests/check_unit.cpp)
target_link_libraries(check_unit PRIVATE kaos_check)
target_include_directories(check_unit PRIVATE lib/check/src)
kaos_model_launcher(check_launch "${KAOS_MODEL_MEMORY_MAX}")
file(STRINGS lib/check/tests/check_unit.cpp check_lines REGEX "^    {\"[a-z.-]+\", &")
foreach(line IN LISTS check_lines)
  string(REGEX REPLACE "^    {\"([a-z.-]+)\".*" "check.\\1" name "${line}")
  string(REGEX REPLACE "^check\\." "" arg "${name}")
  add_test(NAME ${name} COMMAND ${check_launch} $<TARGET_FILE:check_unit> ${arg})
  set_tests_properties(${name} PROPERTIES LABELS check-unit)
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS lib/check/tests/check_unit.cpp)

kaos_add_model(check_litmus LITMUS SOURCES lib/check/litmus/litmus.cpp)
kaos_add_model(model_s1 SOURCES tests/model/ring/s1.cpp LIBS kaos_ring)
add_test(NAME check.determinism
  COMMAND ${CMAKE_COMMAND} "-DLAUNCH=${check_launch}" -DEXE=$<TARGET_FILE:model_s1>
          -DCASE=s1.full-1slot -P ${PROJECT_SOURCE_DIR}/lib/check/tests/same_twice.cmake)
set_tests_properties(check.determinism PROPERTIES LABELS check-unit)
kaos_add_model(model_s2 SOURCES tests/model/object/s2.cpp LIBS kaos_object
  FULL s2.counted s2.two-deaths s2.counted.flaw.free-ignoring-pins)
