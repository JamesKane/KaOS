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

foreach(program IN ITEMS init spawn child tlbstress ipc ipcpeer pager pagepeer storm stormer waits addr addrpeer ring ringpeer stuck lease trips trippeer deaths deathspeer tree treepeer debug debugpeer budgets traps virtio virtiopeer demo demopeer statuses)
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

# The launcher of programs that have a libroot (LLD-03.1 §4.1), with the libraries `init` will use.
add_executable(launcher start.S launcher.cpp
  ${KAOS_SRC}/lib/elf/src/elf.cpp
  ${KAOS_SRC}/system/libs/imageload/src/boot.cpp
  ${KAOS_SRC}/system/libs/imageload/src/error_text.cpp
  ${KAOS_SRC}/system/libs/launch/src/launch.cpp
  ${KAOS_SRC}/system/runtime/startup/src/startup.cpp)
target_include_directories(launcher PRIVATE ${KAOS_SRC}/lib/elf/include
  ${KAOS_SRC}/system/libs/imageload/include ${KAOS_SRC}/system/libs/launch/include
  ${KAOS_SRC}/system/runtime/startup/include)
target_link_libraries(launcher PRIVATE p1_rt)
target_link_options(launcher PRIVATE -Wl,--no-undefined -Wl,-z,separate-code -Wl,-z,norelro)
set_target_properties(launcher PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/files)

# The litmus runner (LLD-01.3 §8.2), its code made from tests/litmus/*.litmus; and its control, the
# same without a fence.
file(GLOB litmus CONFIGURE_DEPENDS ${KAOS_SRC}/tests/litmus/*.litmus)
set(runner ${KAOS_SRC}/tests/litmus/runner)
foreach(t IN ITEMS "litmus;" "litmus-nofence;--no-fences")
  list(GET t 0 name)
  list(GET t 1 option)
  add_custom_command(OUTPUT ${name}.S
    COMMAND ${Python3_EXECUTABLE} ${runner}/generate.py ${option} ${name}.S ${litmus}
    DEPENDS ${runner}/generate.py ${litmus} ${KAOS_SRC}/tests/litmus/EXPECTED VERBATIM COMMAND_EXPAND_LISTS)
  add_executable(${name} start.S ${runner}/litmus.cpp ${CMAKE_CURRENT_BINARY_DIR}/${name}.S)
  target_compile_definitions(${name} PRIVATE KAOS_LITMUS_RUNS=10000000)
  target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(${name} PRIVATE p1_rt)
  target_link_options(${name} PRIVATE -Wl,--no-undefined -Wl,-z,separate-code -Wl,-z,norelro)
  set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/files)
endforeach()
