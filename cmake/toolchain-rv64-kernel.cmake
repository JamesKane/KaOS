# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The kernel's toolchain, regimes K and K-core (LLD-12.6 §4.2, §2.2): freestanding RV64 without
# F, D or V (HLD-02 §4.5), C++ headers from the freestanding libc++ install (§4.3).
#   KERNEL_CXX_HEADERS      the install prefix of the kernel-cxx-headers sub-build
#   KAOS_HEADERS_BOOTSTRAP  1 while that sub-build itself configures libc++ (no c++/v1 yet)
include(${CMAKE_CURRENT_LIST_DIR}/KaosToolchain.cmake)

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR riscv64)
set(KAOS_RV64_TRIPLE riscv64-unknown-none-elf)
set(CMAKE_C_COMPILER_TARGET ${KAOS_RV64_TRIPLE})
set(CMAKE_CXX_COMPILER_TARGET ${KAOS_RV64_TRIPLE})
set(CMAKE_ASM_COMPILER_TARGET ${KAOS_RV64_TRIPLE})
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

execute_process(COMMAND ${CMAKE_C_COMPILER} -print-resource-dir
  OUTPUT_VARIABLE KAOS_CLANG_RESOURCE_DIR OUTPUT_STRIP_TRAILING_WHITESPACE)

set(KAOS_KERNEL_ISYSTEM "")
if(NOT KAOS_HEADERS_BOOTSTRAP)
  if(NOT KERNEL_CXX_HEADERS)
    message(FATAL_ERROR "toolchain-rv64-kernel: KERNEL_CXX_HEADERS (the freestanding libc++ "
                        "install, LLD-12.6 §4.3) is not set")
  endif()
  string(APPEND KAOS_KERNEL_ISYSTEM " -isystem ${KERNEL_CXX_HEADERS}/include/c++/v1")
endif()
string(APPEND KAOS_KERNEL_ISYSTEM
  " -isystem ${KAOS_SRC}/kernel/include/libc-min -isystem ${KAOS_CLANG_RESOURCE_DIR}/include")

# -fno-plt (LLD-12.6 §4.2) is left out: clang ignores it for non-PIC RISC-V code and warns,
# which -Werror makes fatal; a static non-PIC kernel has no PLT to avoid.
set(KAOS_KERNEL_FLAGS
  "-march=rv64imac_zicsr_zifencei_zba_zbb -mabi=lp64 -mcmodel=medany"
  "-ffreestanding -fno-builtin -nostdlibinc${KAOS_KERNEL_ISYSTEM}"
  "-fno-asynchronous-unwind-tables -fno-unwind-tables"
  "-fno-pic -fno-pie"
  "-fno-omit-frame-pointer -mno-omit-leaf-frame-pointer"
  "-fstack-protector-strong -ftrivial-auto-var-init=zero -fno-strict-aliasing"
  "-ffunction-sections -fdata-sections -DKAOS_KERNEL=1")
list(JOIN KAOS_KERNEL_FLAGS " " KAOS_KERNEL_FLAGS)
set(KAOS_KERNEL_CXX_ONLY
  "-fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit")

set(CMAKE_C_FLAGS_INIT "${KAOS_COMMON_FLAGS} ${KAOS_KERNEL_FLAGS}")
set(CMAKE_CXX_FLAGS_INIT "${KAOS_COMMON_FLAGS} ${KAOS_KERNEL_FLAGS} ${KAOS_KERNEL_CXX_ONLY}")
set(CMAKE_ASM_FLAGS_INIT "${KAOS_KERNEL_FLAGS}")
# Debug and release flavours (§4.4) set -O1 or -O2 and KAOS_DEBUG per target.
set(CMAKE_C_FLAGS_DEBUG_INIT "")
set(CMAKE_CXX_FLAGS_DEBUG_INIT "")

# The kernel links with ld.lld directly (§4.2 "Link"); these apply to any executable CMake
# links for this target, such as the header probe's.
set(CMAKE_EXE_LINKER_FLAGS_INIT
  "-fuse-ld=lld -nostdlib -static -Wl,--no-dynamic-linker -Wl,--build-id=sha1 -Wl,-z,noexecstack")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
