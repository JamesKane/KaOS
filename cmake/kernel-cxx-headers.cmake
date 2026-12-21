# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The kernel's freestanding C++ headers (LLD-12.6 §4.3): libc++ of the pinned tag, configured
# for riscv64-unknown-none-elf with every hosted feature off, installed headers-only into
# <build>/kernel-cxx-headers. Defines the superbuild target `kernel-cxx-headers` and sets
# KERNEL_CXX_HEADERS. Built once per tree; ExternalProject's stamps skip it after that.
include_guard(GLOBAL)

set(KERNEL_CXX_HEADERS ${CMAKE_BINARY_DIR}/kernel-cxx-headers)

if(NOT KAOS_LLVM_SRC)
  # §6: fail where the headers are needed, naming what to do; host-only presets never get here.
  file(STRINGS ${CMAKE_SOURCE_DIR}/tools/versions.txt tag_line REGEX "^llvm-tag ")
  string(REGEX REPLACE "^llvm-tag +" "" tag "${tag_line}")
  add_custom_target(kernel-cxx-headers
    COMMAND ${CMAKE_COMMAND} -E echo
            "kernel-cxx-headers: KAOS_LLVM_SRC is not set. Check out LLVM at ${tag} and configure with -DKAOS_LLVM_SRC=<dir> (LLD-12.6 §4.3)."
    COMMAND ${CMAKE_COMMAND} -E false
    VERBATIM)
  return()
endif()

ExternalProject_Add(kernel-cxx-headers
  SOURCE_DIR ${KAOS_LLVM_SRC}/runtimes
  BINARY_DIR ${KERNEL_CXX_HEADERS}/build
  INSTALL_DIR ${KERNEL_CXX_HEADERS}
  CMAKE_ARGS
    -G Ninja
    -DCMAKE_TOOLCHAIN_FILE=${CMAKE_SOURCE_DIR}/cmake/toolchain-rv64-kernel.cmake
    -DKAOS_HEADERS_BOOTSTRAP=1
    -DKAOS_LLVM_ROOT=${KAOS_LLVM_ROOT}
    -DKAOS_SRC=${CMAKE_SOURCE_DIR}
    -DCMAKE_INSTALL_PREFIX=${KERNEL_CXX_HEADERS}
    -DLLVM_ENABLE_RUNTIMES=libcxx
    -DLIBCXX_CXX_ABI=none
    -DLIBCXX_ENABLE_SHARED=OFF -DLIBCXX_ENABLE_STATIC=OFF
    -DLIBCXX_ENABLE_THREADS=OFF -DLIBCXX_ENABLE_MONOTONIC_CLOCK=OFF
    -DLIBCXX_ENABLE_FILESYSTEM=OFF -DLIBCXX_ENABLE_LOCALIZATION=OFF
    -DLIBCXX_ENABLE_WIDE_CHARACTERS=OFF -DLIBCXX_ENABLE_RANDOM_DEVICE=OFF
    -DLIBCXX_ENABLE_UNICODE=OFF -DLIBCXX_ENABLE_EXCEPTIONS=OFF -DLIBCXX_ENABLE_RTTI=OFF
    -DLIBCXX_HARDENING_MODE=none
    -DLIBCXX_INCLUDE_TESTS=OFF -DLIBCXX_INCLUDE_BENCHMARKS=OFF -DLLVM_INCLUDE_TESTS=OFF
    -DLIBCXX_INCLUDE_DOCS=OFF
  BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --target install-cxx-headers
  INSTALL_COMMAND ""
  BUILD_ALWAYS OFF)
