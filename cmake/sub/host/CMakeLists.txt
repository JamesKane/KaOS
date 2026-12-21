# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The `host` sub-build (LLD-12.6 §4.1): the libraries built for the host, the model checker,
# its own tests and the model tests. Driven by the superbuild with toolchain-host.cmake; reads
# the source tree at KAOS_SRC.
cmake_minimum_required(VERSION 3.28)
project(KaOS-host LANGUAGES C CXX ASM)

if(NOT KAOS_SRC)
  message(FATAL_ERROR "The host sub-build is driven by the top-level CMakeLists.txt (KAOS_SRC unset)")
endif()
if(NOT EXISTS "${KAOS_LLVM_ROOT}/include/c++/v1/__config")
  message(FATAL_ERROR "The pinned LLVM's libc++ is not installed under ${KAOS_LLVM_ROOT}/include/c++/v1 "
                      "(Fedora: libcxx-devel libcxxabi-devel; LLD-12.6 §2.1)")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
add_compile_options(-ffile-prefix-map=${CMAKE_BINARY_DIR}=/kaos-build)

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
include(${KAOS_SRC}/cmake/KaosModel.cmake)
set(S ${KAOS_SRC})

# Regime K libraries: header-only templates over a world.
add_library(kaos_abi INTERFACE)
target_include_directories(kaos_abi INTERFACE ${S}/kernel/include)
add_library(kaos_sync INTERFACE)
target_include_directories(kaos_sync INTERFACE ${S}/lib/sync/include)
add_library(kaos_ring INTERFACE)
target_include_directories(kaos_ring INTERFACE ${S}/lib/ring/include)
target_link_libraries(kaos_ring INTERFACE kaos_sync kaos_abi)
add_library(kaos_object INTERFACE)
target_include_directories(kaos_object INTERFACE ${S}/lib/object/include)
target_link_libraries(kaos_object INTERFACE kaos_sync)

# Regime H: the checker.
add_library(kaos_check STATIC
  ${S}/lib/check/src/checker.cpp ${S}/lib/check/src/fiber.cpp ${S}/lib/check/src/fingerprint_set.cpp
  ${S}/lib/check/src/fiber_x86_64.S)
target_include_directories(kaos_check PUBLIC ${S}/lib/check/include)
target_link_libraries(kaos_check PUBLIC kaos_sync)

# The checker's own tests (LLD-02.8 §8.3): fibers, the visited set, replay; and determinism.
add_executable(check_unit ${S}/lib/check/tests/check_unit.cpp)
target_link_libraries(check_unit PRIVATE kaos_check)
target_include_directories(check_unit PRIVATE ${S}/lib/check/src)
kaos_model_launcher(check_launch "${KAOS_MODEL_MEMORY_MAX}")
file(STRINGS ${S}/lib/check/tests/check_unit.cpp check_lines REGEX "^    {\"[a-z.-]+\", &")
foreach(line IN LISTS check_lines)
  string(REGEX REPLACE "^    {\"([a-z.-]+)\".*" "check.\\1" name "${line}")
  string(REGEX REPLACE "^check\\." "" arg "${name}")
  add_test(NAME ${name} COMMAND ${check_launch} $<TARGET_FILE:check_unit> ${arg})
  set_tests_properties(${name} PROPERTIES LABELS check-unit)
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${S}/lib/check/tests/check_unit.cpp)

kaos_add_model(check_litmus LITMUS SOURCES ${S}/lib/check/litmus/litmus.cpp)
kaos_add_model(model_s1 SOURCES ${S}/tests/model/ring/s1.cpp LIBS kaos_ring)
add_test(NAME check.determinism
  COMMAND ${CMAKE_COMMAND} "-DLAUNCH=${check_launch}" -DEXE=$<TARGET_FILE:model_s1>
          -DCASE=s1.full-1slot -P ${S}/lib/check/tests/same_twice.cmake)
set_tests_properties(check.determinism PROPERTIES LABELS check-unit)
kaos_add_model(model_s2 SOURCES ${S}/tests/model/object/s2.cpp LIBS kaos_object
  FULL s2.counted s2.two-deaths s2.counted.flaw.free-ignoring-pins)
