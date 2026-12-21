# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# P1 test programs (LLD-12.6 §4.2, §2.2): freestanding RV64GC user code, regime S with these
# flags, the same header roots as the kernel. Replaced by real libroot programs in P2.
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
if(NOT KERNEL_CXX_HEADERS)
  message(FATAL_ERROR "toolchain-rv64-p1user: KERNEL_CXX_HEADERS (LLD-12.6 §4.3) is not set")
endif()

set(KAOS_P1USER_FLAGS
  "-march=rv64gc_zba_zbb -mabi=lp64d -mcmodel=medany"
  "-ffreestanding -nostdlibinc -isystem ${KERNEL_CXX_HEADERS}/include/c++/v1"
  "-isystem ${KAOS_SRC}/kernel/include/libc-min -isystem ${KAOS_CLANG_RESOURCE_DIR}/include"
  "-fno-pic -fno-pie -fstack-protector-strong -O1")
list(JOIN KAOS_P1USER_FLAGS " " KAOS_P1USER_FLAGS)

set(CMAKE_C_FLAGS_INIT "${KAOS_COMMON_FLAGS} ${KAOS_P1USER_FLAGS}")
set(CMAKE_CXX_FLAGS_INIT
  "${KAOS_COMMON_FLAGS} ${KAOS_P1USER_FLAGS} -fno-exceptions -fno-rtti -fno-threadsafe-statics")
set(CMAKE_ASM_FLAGS_INIT "${KAOS_P1USER_FLAGS}")
set(CMAKE_EXE_LINKER_FLAGS_INIT
  "-fuse-ld=lld -nostdlib -static -Wl,--no-dynamic-linker -Wl,--image-base=0x100000"
  " -Wl,-z,max-page-size=4096 -Wl,--build-id=sha1")
string(REPLACE "; " " " CMAKE_EXE_LINKER_FLAGS_INIT "${CMAKE_EXE_LINKER_FLAGS_INIT}")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
