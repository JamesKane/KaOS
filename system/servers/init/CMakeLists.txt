# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# `init` (LLD-03.2): static, freestanding, with neither libroot nor a heap. The host sub-build makes
# a program of the same sources (cmake/sub/host/h3.cmake).
include(${CMAKE_CURRENT_LIST_DIR}/sources.cmake)
# kaos-init-count is the control of the QEMU test `safe`.
set_source_files_properties(${KAOS_SRC}/kernel/core/libc/string.cpp PROPERTIES COMPILE_OPTIONS "-fno-builtin")
foreach(init kaos-init kaos-init-count)
  add_executable(${init} start.S ${KAOS_INIT_SOURCES}
    ${KAOS_SRC}/lib/bootfs/src/boot.cpp
    ${KAOS_SRC}/lib/bootfs/src/elf.cpp
    ${KAOS_SRC}/lib/bootfs/src/tables.cpp
    ${KAOS_SRC}/lib/elf/src/elf.cpp
    ${KAOS_SRC}/lib/fdt/src/fdt.cpp
    ${KAOS_SRC}/kernel/core/libc/string.cpp)
  target_include_directories(${init} PRIVATE ${KAOS_INIT_INCLUDES} ${KAOS_SRC}/kernel/include
    ${KAOS_SRC}/lib/bootfs/include ${KAOS_SRC}/lib/elf/include ${KAOS_SRC}/lib/fdt/include
    ${KAOS_SRC}/lib/sync/include)
  target_compile_options(${init} PRIVATE -O2 -fno-omit-frame-pointer)
  target_link_options(${init} PRIVATE -Wl,--no-undefined -Wl,-z,separate-code -Wl,-z,norelro)
  set_target_properties(${init} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/files)
endforeach()
target_compile_definitions(kaos-init-count PRIVATE KAOS_INIT_FLAW_COUNT_LOST=1)
