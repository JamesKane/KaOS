# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The KaOS superbuild (LLD-12.6 §4.1). It compiles nothing itself: it checks the pinned tools
# and drives the sub-builds, each a CMake project of its own with its own toolchain file:
#   host                the libraries, the model checker and the host tests (toolchain-host)
#   kernel-cxx-headers  the kernel's freestanding libc++ headers (§4.3)
#   kernel-rv64         the kernel images, debug and release (toolchain-rv64-kernel)
#   user-p1             P1's test programs (toolchain-rv64-p1user)
#   llvm-kaos           Clang and LLD for KaOS programs, in a cache outside the tree (LLD-10.5 §4.1)
#   sysroot             what KaOS programs link with: libroot, the loader, libc++ (toolchain-rv64-kaos)
#   system              programs for KaOS itself (toolchain-rv64-kaos)
#   images              bootfs images for the QEMU tests
# KAOS_SUBBUILDS (set by each preset) names the sub-builds to drive. One `ctest` at the top runs
# every sub-build's tests.
cmake_minimum_required(VERSION 3.28)
project(KaOS LANGUAGES NONE)

set(KAOS_LLVM_ROOT "/usr" CACHE PATH "Root of the pinned LLVM install (tools/versions.txt)")
set(KAOS_LLVM_SRC "$ENV{KAOS_LLVM_SRC}" CACHE PATH "LLVM source at the pinned tag, for the kernel's C++ headers")
set(KAOS_HOST_SANITIZE "" CACHE STRING "Sanitizers for the host sub-build: address;undefined, or thread")
set(KAOS_SUBBUILDS "host;kernel-rv64;user-p1;llvm-kaos;sysroot;system;images" CACHE STRING "The sub-builds this tree drives")

include(cmake/KaosCommon.cmake)
kaos_check_versions()
kaos_source_date_epoch(KAOS_SOURCE_DATE_EPOCH)
kaos_version(KAOS_VERSION)
message(STATUS "KaOS ${KAOS_VERSION}, SOURCE_DATE_EPOCH ${KAOS_SOURCE_DATE_EPOCH}, sub-builds: ${KAOS_SUBBUILDS}")

enable_testing()

# The QEMU tests' resource spec (LLD-12.6 §7): KAOS_QEMU_JOBS slots, by default half the host's
# logical cores, and never fewer than the 8-hart configurations' 4, or CTest could not run them.
# ctest reads it from CTEST_RESOURCE_SPEC_FILE, so `ctest -j` needs no extra option.
cmake_host_system_information(RESULT kaos_host_cores QUERY NUMBER_OF_LOGICAL_CORES)
math(EXPR kaos_default_qemu_jobs "${kaos_host_cores} / 2")
set(KAOS_QEMU_JOBS ${kaos_default_qemu_jobs} CACHE STRING "QEMU slots for ctest (host cores / 2)")
set(kaos_qemu_slots ${KAOS_QEMU_JOBS})
if(kaos_qemu_slots LESS 4)
  set(kaos_qemu_slots 4)
endif()
file(CONFIGURE OUTPUT ${CMAKE_BINARY_DIR}/ctest-resources.json CONTENT
  "{\"version\": {\"major\": 1, \"minor\": 0}, \"local\": [{\"qemu_slots\": [{\"id\": \"0\", \"slots\": @kaos_qemu_slots@}]}]}\n"
  @ONLY)
set(CTEST_RESOURCE_SPEC_FILE ${CMAKE_BINARY_DIR}/ctest-resources.json)
kaos_add_check(check-versions
  COMMAND ${CMAKE_COMMAND} -E env "KAOS_LLVM_ROOT=${KAOS_LLVM_ROOT}" "KAOS_LLVM_SRC=${KAOS_LLVM_SRC}"
          ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check/check-versions
  CONTROL ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check/check-versions --control
  CONTROL_REASON "llvm-version-string: .*swiftlang")

# The source checks (LLD-12.6 §4.6). Each has a control on a fixture it must reject, for the
# reason given. check-format and check-tidy look at changed files only unless KAOS_CHECK_ALL=1.
find_program(KAOS_CLANG_FORMAT clang-format HINTS ${KAOS_LLVM_ROOT}/bin REQUIRED)
find_program(KAOS_CLANG_TIDY clang-tidy HINTS ${KAOS_LLVM_ROOT}/bin REQUIRED)
set(check_dir ${CMAKE_SOURCE_DIR}/tools/check)
kaos_add_check(check-spdx
  COMMAND ${Python3_EXECUTABLE} ${check_dir}/check-spdx
  CONTROL ${Python3_EXECUTABLE} ${check_dir}/check-spdx --root ${CMAKE_SOURCE_DIR}/tools/fixtures/check-spdx
  CONTROL_REASON "licence is not BSD-2-Clause")
# The KaOS toolchain's patches apply to the pinned LLVM (LLD-10.5 §4.1, §8 `patches.apply`).
if(KAOS_LLVM_SRC)
  kaos_add_check(check-llvm-patches
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/llvm-kaos check --src ${KAOS_LLVM_SRC}
    CONTROL ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/llvm-kaos check --src ${KAOS_LLVM_SRC}
            --patches ${CMAKE_SOURCE_DIR}/tools/fixtures/llvm-patches
    CONTROL_REASON "0002-wrong-context.patch does not apply")
endif()
set(regime_cc "")
set(tidy_cc "")
if("host" IN_LIST KAOS_SUBBUILDS)
  list(APPEND tidy_cc ${CMAKE_BINARY_DIR}/host)
endif()
if("kernel-rv64" IN_LIST KAOS_SUBBUILDS)
  list(APPEND regime_cc --compile-commands kernel-rv64=${CMAKE_BINARY_DIR}/kernel-rv64/compile_commands.json)
  list(APPEND tidy_cc ${CMAKE_BINARY_DIR}/kernel-rv64)
endif()
if("user-p1" IN_LIST KAOS_SUBBUILDS)
  list(APPEND regime_cc --compile-commands user-p1=${CMAKE_BINARY_DIR}/user-p1/compile_commands.json)
  list(APPEND tidy_cc ${CMAKE_BINARY_DIR}/user-p1)
endif()
foreach(sub sysroot system)
  if("${sub}" IN_LIST KAOS_SUBBUILDS)
    list(APPEND regime_cc --compile-commands ${sub}=${CMAKE_BINARY_DIR}/${sub}/compile_commands.json)
    list(APPEND tidy_cc ${CMAKE_BINARY_DIR}/${sub})
  endif()
endforeach()
kaos_add_check(check-regimes
  COMMAND ${Python3_EXECUTABLE} ${check_dir}/check-regimes ${regime_cc}
  CONTROL ${Python3_EXECUTABLE} ${check_dir}/check-regimes --root ${CMAKE_SOURCE_DIR}/tools/fixtures/check-regimes
  CONTROL_REASON "rule 3: K-core includes")
# Rule 4's control: a kernel file among a user program's objects.
add_test(NAME check-regimes.control-user
  COMMAND ${Python3_EXECUTABLE} ${check_dir}/check-regimes --root ${CMAKE_SOURCE_DIR}/tools/fixtures/check-regimes
          --compile-commands user-p1=${CMAKE_SOURCE_DIR}/tools/fixtures/check-regimes/user-p1.json)
set_tests_properties(check-regimes.control-user PROPERTIES LABELS check
  PASS_REGULAR_EXPRESSION "kcore-arch/a.cpp:1: rule 4: regime K-core compiled in user-p1")
kaos_add_check(check-format
  COMMAND ${Python3_EXECUTABLE} ${check_dir}/check-format --clang-format ${KAOS_CLANG_FORMAT}
  CONTROL ${Python3_EXECUTABLE} ${check_dir}/check-format --clang-format ${KAOS_CLANG_FORMAT}
          --root ${CMAKE_SOURCE_DIR}/tools/fixtures/check-format
  CONTROL_REASON "misformatted/a.cpp: not formatted")
kaos_add_check(check-tidy
  COMMAND ${Python3_EXECUTABLE} ${check_dir}/check-tidy --clang-tidy ${KAOS_CLANG_TIDY}
          --compile-commands ${tidy_cc}
  CONTROL ${Python3_EXECUTABLE} ${check_dir}/check-tidy --clang-tidy ${KAOS_CLANG_TIDY} --control
  CONTROL_REASON "custom-kaos-status-ignored")
# A changed header sends every unit through clang-tidy, which takes minutes.
set_tests_properties(check-tidy PROPERTIES TIMEOUT 1800)

# The QEMU runner against recorded logs (LLD-12.6 §8); needs no QEMU.
# tools/ci's stages run every registered test (HLD-12 §4.12); the control adds one they miss.
kaos_add_check(check-ci-stages
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/ci --coverage ${CMAKE_BINARY_DIR}
  CONTROL ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/ci --coverage ${CMAKE_BINARY_DIR} --control
  CONTROL_REASON "unstaged: ci.control.unstaged")
add_test(NAME qemu-run-selftest COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check/qemu-run-selftest)
set_tests_properties(qemu-run-selftest PROPERTIES LABELS check)

include(ExternalProject)
string(REPLACE ";" "|" sanitize "${KAOS_HOST_SANITIZE}")
set(KAOS_SUB_ARGS
  -G Ninja
  -DKAOS_SRC=${CMAKE_SOURCE_DIR}
  -DKAOS_LLVM_ROOT=${KAOS_LLVM_ROOT}
  -DKAOS_VERSION=${KAOS_VERSION}
  -DSOURCE_DATE_EPOCH=${KAOS_SOURCE_DATE_EPOCH})

set(subtests "")
macro(kaos_subbuild name)
  cmake_parse_arguments(SB "" "TOOLCHAIN" "DEPENDS;ARGS" ${ARGN})
  ExternalProject_Add(${name}
    SOURCE_DIR ${CMAKE_SOURCE_DIR}/cmake/sub/${name}
    BINARY_DIR ${CMAKE_BINARY_DIR}/${name}
    LIST_SEPARATOR |
    CMAKE_ARGS ${KAOS_SUB_ARGS} -DCMAKE_TOOLCHAIN_FILE=${CMAKE_SOURCE_DIR}/cmake/${SB_TOOLCHAIN} ${SB_ARGS}
    DEPENDS ${SB_DEPENDS}
    BUILD_ALWAYS ON
    INSTALL_COMMAND ""
    USES_TERMINAL_BUILD ON)
  string(APPEND subtests
    "if(EXISTS \"${CMAKE_BINARY_DIR}/${name}/CTestTestfile.cmake\")\n"
    "  subdirs(\"${CMAKE_BINARY_DIR}/${name}\")\n"
    "endif()\n")
endmacro()

# Clang and LLD for KaOS programs (LLD-10.5 §4.1). The script keeps them in a cache outside the
# tree, so this is quick but for the first time.
if("llvm-kaos" IN_LIST KAOS_SUBBUILDS)
  add_custom_target(llvm-kaos ALL
    COMMAND ${CMAKE_COMMAND} -E env "KAOS_LLVM_ROOT=${KAOS_LLVM_ROOT}"
            ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/llvm-kaos build --src ${KAOS_LLVM_SRC}
    USES_TERMINAL VERBATIM)
endif()
if("host" IN_LIST KAOS_SUBBUILDS)
  kaos_subbuild(host TOOLCHAIN toolchain-host.cmake ARGS -DKAOS_HOST_SANITIZE=${sanitize})
  set(host_dep host)
endif()
if("kernel-rv64" IN_LIST KAOS_SUBBUILDS OR "user-p1" IN_LIST KAOS_SUBBUILDS OR "sysroot" IN_LIST KAOS_SUBBUILDS)
  include(cmake/kernel-cxx-headers.cmake)
endif()
if("kernel-rv64" IN_LIST KAOS_SUBBUILDS)
  kaos_subbuild(kernel-rv64 TOOLCHAIN toolchain-rv64-kernel.cmake
    DEPENDS kernel-cxx-headers ${host_dep} ARGS -DKERNEL_CXX_HEADERS=${KERNEL_CXX_HEADERS})
  set(kernel_dep kernel-rv64)
endif()
if("user-p1" IN_LIST KAOS_SUBBUILDS)
  kaos_subbuild(user-p1 TOOLCHAIN toolchain-rv64-p1user.cmake
    DEPENDS kernel-cxx-headers ARGS -DKERNEL_CXX_HEADERS=${KERNEL_CXX_HEADERS})
  set(user_dep user-p1)
endif()
if("sysroot" IN_LIST KAOS_SUBBUILDS)
  # Where llvm-kaos puts the compiler of the present patches. Another one than last time makes
  # everything built with the old one void.
  set(KAOS_SYSROOT ${CMAKE_BINARY_DIR}/sysroot/root)
  file(GLOB llvm_patches CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/third_party/llvm-patches/*)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${llvm_patches} ${CMAKE_SOURCE_DIR}/tools/llvm-kaos)
  execute_process(COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/llvm-kaos where
    OUTPUT_VARIABLE KAOS_TOOLCHAIN OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
  if(NOT "${KAOS_TOOLCHAIN_USED}" STREQUAL "${KAOS_TOOLCHAIN}")
    file(REMOVE_RECURSE ${CMAKE_BINARY_DIR}/sysroot ${CMAKE_BINARY_DIR}/system
      ${CMAKE_BINARY_DIR}/sysroot-prefix ${CMAKE_BINARY_DIR}/system-prefix)
    set(KAOS_TOOLCHAIN_USED ${KAOS_TOOLCHAIN} CACHE INTERNAL "the toolchain that sysroot and system were built with")
  endif()
  if("llvm-kaos" IN_LIST KAOS_SUBBUILDS)
    set(llvm_dep llvm-kaos)
  endif()
  set(kaos_args -DKAOS_LLVM_ROOT=${KAOS_LLVM_ROOT} -DKAOS_TOOLCHAIN=${KAOS_TOOLCHAIN} -DKAOS_SYSROOT=${KAOS_SYSROOT}
    -DKAOS_LLVM_SRC=${KAOS_LLVM_SRC} -DKERNEL_CXX_HEADERS=${KERNEL_CXX_HEADERS})
  kaos_subbuild(sysroot TOOLCHAIN toolchain-rv64-kaos.cmake DEPENDS kernel-cxx-headers ${llvm_dep} ARGS ${kaos_args})
  if("system" IN_LIST KAOS_SUBBUILDS)
    kaos_subbuild(system TOOLCHAIN toolchain-rv64-kaos.cmake DEPENDS sysroot ARGS ${kaos_args})
    set(system_dep system)
  endif()
endif()
if("images" IN_LIST KAOS_SUBBUILDS)
  set(KAOS_BOARDS "" CACHE STRING "The boards here to run tests on: a list (LLD-12.4 §4.9)")
  string(REPLACE ";" "|" kaos_boards "${KAOS_BOARDS}")
  ExternalProject_Add(images
    SOURCE_DIR ${CMAKE_SOURCE_DIR}/cmake/sub/images
    BINARY_DIR ${CMAKE_BINARY_DIR}/images
    LIST_SEPARATOR |
    CMAKE_ARGS ${KAOS_SUB_ARGS} -DKAOS_BUILD_ROOT=${CMAKE_BINARY_DIR} -DKAOS_BOARDS=${kaos_boards}
    DEPENDS ${host_dep} ${kernel_dep} ${user_dep} ${system_dep}
    BUILD_ALWAYS ON
    INSTALL_COMMAND "")
  string(APPEND subtests
    "if(EXISTS \"${CMAKE_BINARY_DIR}/images/CTestTestfile.cmake\")\n"
    "  subdirs(\"${CMAKE_BINARY_DIR}/images\")\n"
    "endif()\n")
endif()

# Tests are registered here, at the top (§4.1): CTest descends into each sub-build's own test
# file, so every property a sub-build sets (labels, fixtures, locks, memory caps) is kept.
file(WRITE ${CMAKE_BINARY_DIR}/kaos-subtests.cmake "${subtests}")
set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES ${CMAKE_BINARY_DIR}/kaos-subtests.cmake)
