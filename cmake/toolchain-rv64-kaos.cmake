# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# Programs and libraries for KaOS itself (LLD-10.5 §2): the patched Clang of tools/llvm-kaos and a
# sysroot. KAOS_TOOLCHAIN is where the first is, KAOS_SYSROOT the second; in a tree of its own the
# driver finds its sysroot by itself. What the triple implies is not repeated here.
set(CMAKE_SYSTEM_NAME KaOS)
set(CMAKE_SYSTEM_PROCESSOR riscv64)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES KAOS_TOOLCHAIN KAOS_SYSROOT)
if(NOT KAOS_TOOLCHAIN)
  message(FATAL_ERROR "toolchain-rv64-kaos: KAOS_TOOLCHAIN (`tools/llvm-kaos path`) is not set")
endif()
list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_LIST_DIR}/platform)

set(KAOS_TRIPLE riscv64-unknown-kaos)
foreach(lang C CXX ASM)
  set(CMAKE_${lang}_COMPILER_TARGET ${KAOS_TRIPLE})
endforeach()
# The driver refuses to run without a sysroot, and CMake asks a compiler what it is before it looks
# at CMAKE_SYSROOT: so the option is part of the command.
set(sysroot_option "")
if(KAOS_SYSROOT)
  set(sysroot_option "--sysroot=${KAOS_SYSROOT}")
  file(MAKE_DIRECTORY ${KAOS_SYSROOT})
endif()
set(CMAKE_C_COMPILER ${KAOS_TOOLCHAIN}/bin/clang ${sysroot_option})
set(CMAKE_CXX_COMPILER ${KAOS_TOOLCHAIN}/bin/clang++ ${sysroot_option})
set(CMAKE_ASM_COMPILER ${KAOS_TOOLCHAIN}/bin/clang ${sysroot_option})
foreach(tool AR RANLIB NM OBJCOPY OBJDUMP STRIP READELF)
  string(TOLOWER ${tool} name)
  set(CMAKE_${tool} ${KAOS_TOOLCHAIN}/bin/llvm-${name} CACHE FILEPATH "" FORCE)
endforeach()
set(CMAKE_LINKER ${KAOS_TOOLCHAIN}/bin/ld.lld CACHE FILEPATH "" FORCE)

# Deterministic archives (LLD-12.6 §4.12).
foreach(lang C CXX ASM)
  set(CMAKE_${lang}_ARCHIVE_CREATE "<CMAKE_AR> qcD <TARGET> <LINK_FLAGS> <OBJECTS>")
  set(CMAKE_${lang}_ARCHIVE_APPEND "<CMAKE_AR> qD <TARGET> <LINK_FLAGS> <OBJECTS>")
  set(CMAKE_${lang}_ARCHIVE_FINISH "<CMAKE_RANLIB> -D <TARGET>")
endforeach()

if(KAOS_SYSROOT)
  set(CMAKE_FIND_ROOT_PATH ${KAOS_SYSROOT})
endif()
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
