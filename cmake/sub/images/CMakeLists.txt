# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The `images` sub-build (LLD-12.6 §4.1, §4.5): one bootfs image per manifest a QEMU test names,
# made by the host's `mkimage bootfs` from the user-p1 tree. Manifests and mkimage arrive with
# M1.bootfs and M5.
cmake_minimum_required(VERSION 3.28)
project(KaOS-images LANGUAGES NONE)

if(NOT KAOS_SRC)
  message(FATAL_ERROR "The images sub-build is driven by the top-level CMakeLists.txt (KAOS_SRC unset)")
endif()
enable_testing()

if(EXISTS ${KAOS_SRC}/tests/qemu/CMakeLists.txt)
  add_subdirectory(${KAOS_SRC}/tests/qemu ${CMAKE_BINARY_DIR}/qemu)
endif()
