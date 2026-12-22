# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# What the QEMU tests' boot images are made of (LLD-12.6 §4.5): paths in a manifest are relative
# to this sub-build's output tree.
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/hello.txt ${CMAKE_BINARY_DIR}/files/hello.txt COPYONLY)

# The libraries a program shares with the kernel, built with the programs' flags: the boot
# image's reader and the string functions.
add_library(p1_lib STATIC
  ${KAOS_SRC}/lib/bootfs/src/boot.cpp
  ${KAOS_SRC}/lib/bootfs/src/elf.cpp
  ${KAOS_SRC}/lib/bootfs/src/tables.cpp
  ${KAOS_SRC}/kernel/core/libc/string.cpp)
set_source_files_properties(${KAOS_SRC}/kernel/core/libc/string.cpp PROPERTIES COMPILE_OPTIONS "-fno-builtin")
target_include_directories(p1_lib PUBLIC ${KAOS_SRC}/kernel/include ${KAOS_SRC}/lib/bootfs/include
  ${KAOS_SRC}/lib/ring/include ${KAOS_SRC}/lib/sync/include)

add_library(p1_rt STATIC p1.cpp loader.cpp)
target_link_libraries(p1_rt PUBLIC p1_lib)

foreach(program IN ITEMS init spawn child tlbstress ipc ipcpeer pager pagepeer storm stormer waits addr addrpeer ring ringpeer stuck lease trips trippeer deaths deathspeer tree treepeer debug debugpeer budgets traps virtio virtiopeer)
  add_executable(${program} start.S ${program}.cpp)
  target_link_libraries(${program} PRIVATE p1_rt)
  target_link_options(${program} PRIVATE -Wl,--no-undefined -Wl,-z,separate-code -Wl,-z,norelro)
  set_target_properties(${program} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/files)
endforeach()

# ipc.qtest's control: a server whose answer to 32 words has 31.
add_executable(ipc31 start.S ipc.cpp)
target_compile_definitions(ipc31 PRIVATE KAOS_IPC_ONE_SHORT=1)
target_link_libraries(ipc31 PRIVATE p1_rt)
target_link_options(ipc31 PRIVATE -Wl,--no-undefined -Wl,-z,separate-code -Wl,-z,norelro)
set_target_properties(ipc31 PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/files)
