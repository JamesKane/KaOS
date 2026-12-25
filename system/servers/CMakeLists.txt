# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The servers of the boot image that have a libroot (LLD-03.2 §3.2). `init` is user-p1's.
include(${CMAKE_CURRENT_LIST_DIR}/sources.cmake)
set(CMAKE_SKIP_RPATH ON)
function(kaos_server name out)
  add_executable(${out} ${KAOS_SERVER_${name}} ${KAOS_SERVICE_SOURCES}
    ${KAOS_SRC}/lib/bootfs/src/boot.cpp ${KAOS_SRC}/lib/bootfs/src/tables.cpp
    ${KAOS_SRC}/lib/elf/src/elf.cpp ${KAOS_SRC}/lib/fdt/src/fdt.cpp)
  target_include_directories(${out} PRIVATE ${KAOS_SERVICE_INCLUDES} ${KAOS_SRC}/kernel/include
    ${KAOS_SRC}/lib/bootfs/include ${KAOS_SRC}/lib/elf/include ${KAOS_SRC}/lib/fdt/include
    ${KAOS_SRC}/lib/sync/include)
  target_compile_options(${out} PRIVATE -Wall -Wextra -Werror -O2 -fno-exceptions -fno-rtti
    -ffile-prefix-map=${KAOS_SRC}=/kaos)
  target_link_options(${out} PRIVATE -Wl,--gc-sections -Wl,--as-needed)
  target_compile_definitions(${out} PRIVATE ${ARGN})
  set_target_properties(${out} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/files)
endfunction()
foreach(s IN LISTS KAOS_SERVERS)
  kaos_server(${s} ${s})
endforeach()
kaos_server(kfs kfs)
target_include_directories(vfs PRIVATE ${KAOS_FSCORE_INCLUDES})
target_include_directories(kfs PRIVATE ${KAOS_KFS_INCLUDES})
# The QEMU test `files`: a server that a client can end.
kaos_server(kfs kfs-orders KAOS_KFS_TEST_ORDERS)
target_include_directories(kfs-orders PRIVATE ${KAOS_KFS_INCLUDES})
# The control of the QEMU test `crash`.
kaos_server(debug_server debug_server-onepass KAOS_DEBUG_FLAW_ONE_PASS)
