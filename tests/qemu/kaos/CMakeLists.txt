# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# Programs for the QEMU tests that have a libroot (LLD-10.5 §8); `init` starts them. Their
# manifests name them by their path from user-p1's tree, ../system/files.
set(files ${CMAKE_BINARY_DIR}/files)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${files})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${files})
set(CMAKE_SKIP_RPATH ON)
add_compile_options(-Wall -Wextra -Werror -O1 -ffile-prefix-map=${KAOS_SRC}=/kaos)

add_library(hello1 SHARED hello1.cpp)
add_library(hello2 SHARED hello2.cpp)
add_executable(hello-c hello-c.c)
add_executable(hello-cxx hello-cxx.cpp)
target_link_libraries(hello-cxx PRIVATE hello1 hello2)

# hello's control: no exception can pass a library whose frames nothing describes.
add_library(hello2-unwound SHARED hello2.cpp)
target_compile_options(hello2-unwound PRIVATE -fno-exceptions -fno-unwind-tables -fno-asynchronous-unwind-tables)
set_target_properties(hello2-unwound PROPERTIES NO_SONAME ON)
target_link_options(hello2-unwound PRIVATE -Wl,-soname,libhello2.so)

add_library(addon MODULE addon.cpp)
add_library(addon-static MODULE addon.cpp)
target_compile_definitions(addon-static PRIVATE KAOS_ADDON_STATIC=1)
set_target_properties(addon addon-static PROPERTIES PREFIX lib)
foreach(t addon addon-static) # they call the program
  target_link_options(${t} PRIVATE -Wl,-z,undefs)
endforeach()
add_executable(dlopen dlopen.cpp)
target_link_options(dlopen PRIVATE -Wl,--export-dynamic-symbol=addon_event)
add_executable(ifunc ifunc.c)

# libroot's layer; the second is the control of the table from statuses to error numbers.
foreach(t libroot libroot-status)
  add_executable(${t} libroot.cpp ${KAOS_SRC}/system/runtime/libroot/os/errors.cpp
    ${KAOS_SRC}/system/runtime/startup/src/startup.cpp)
  target_compile_definitions(${t} PRIVATE _KAOS_SOURCE)
  target_include_directories(${t} PRIVATE ${KAOS_SRC}/system/runtime/libroot/os
    ${KAOS_SRC}/system/runtime/startup/include ${KAOS_SRC}/lib/bootfs/include)
endforeach()
target_compile_definitions(libroot-status PRIVATE KAOS_ROOT_FLAW_STATUS=1)
add_executable(files files.cpp)
add_executable(signals signals.cpp)
add_executable(children children.cpp ${KAOS_SRC}/system/runtime/startup/src/startup.cpp)
target_include_directories(children PRIVATE ${KAOS_SRC}/system/runtime/startup/include
  ${KAOS_SRC}/lib/bootfs/include)
add_executable(pipes pipes.cpp)
add_executable(terminal terminal.cpp ${KAOS_SRC}/system/libs/pty/src/line.cpp ${KAOS_SRC}/system/libs/pty/src/master.cpp
  ${KAOS_SRC}/system/runtime/startup/src/startup.cpp)
target_include_directories(terminal PRIVATE ${KAOS_SRC}/system/libs/pty/include ${KAOS_SRC}/lib/pipe/include
  ${KAOS_SRC}/lib/ring/include ${KAOS_SRC}/lib/sync/include ${KAOS_SRC}/system/libs/service/include
  ${KAOS_SRC}/system/runtime/startup/include ${KAOS_SRC}/lib/bootfs/include)
add_executable(kernelkit kernelkit.cpp)
foreach(t bemessage bemessage-hidden)
  add_executable(${t} bemessage.cpp)
  target_link_libraries(${t} PRIVATE be)
endforeach()
target_compile_options(bemessage-hidden PRIVATE -fvisibility=hidden) # the control: its classes are not exported

add_executable(loopers loopers.cpp)
target_link_libraries(loopers PRIVATE be)
# The Storage Kit against the vfs and KFS's server: the host tests' program.
add_executable(storagekit ${KAOS_SRC}/tests/h3/programs/storage_kit.cpp ${KAOS_SRC}/system/tools/hey/parse.cpp
  ${KAOS_SRC}/system/tools/hey/ref.cpp)
target_link_libraries(storagekit PRIVATE be)

# Teams that send each other messages. The second is the host tests' program, with libbe's sources
# in it: it speaks the transport's protocol by hand too.
include(${KAOS_SRC}/system/kits/sources.cmake)
set(BE_PRIVATE ${KAOS_SRC}/system/kits/app/private ${KAOS_SRC}/system/kits/kernel/private
  ${KAOS_SRC}/system/runtime/startup/include ${KAOS_SRC}/system/libs/service/include)
add_executable(teams teams.cpp)
target_include_directories(teams PRIVATE ${BE_PRIVATE})
target_link_libraries(teams PRIVATE be)
add_executable(messages team_kit.cpp ${KAOS_SRC}/tests/h3/programs/messages.cpp ${KAOS_BE_SOURCES})
target_compile_definitions(messages PRIVATE KAOS_BE_COUNTS=1)
target_include_directories(messages PRIVATE ${BE_PRIVATE} ${KAOS_SRC}/lib/sync/include ${KAOS_SRC}/lib/ring/include
  ${KAOS_BE_STORAGE_INCLUDES} ${KAOS_SRC}/kernel/include)

# Ends in the way that its argument names. Its frames are those that the report shows.
add_executable(crash crash.cpp)
target_compile_options(crash PRIVATE -fno-optimize-sibling-calls)
target_include_directories(crash PRIVATE ${KAOS_SRC}/system/runtime/startup/include)
target_link_options(crash PRIVATE -Wl,--as-needed) # no libc++ in its image

# `launch.fail`: it needs a library that the image does not have.
add_library(nothing SHARED hello1.cpp)
add_executable(missing hello-c.c)
target_link_libraries(missing PRIVATE -Wl,--no-as-needed nothing)

# `abi.private`: it needs a version that only the system's own programs may.
add_library(private_kit SHARED private_kit.c)
target_link_options(private_kit PRIVATE -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/private_kit.map)
set_target_properties(private_kit PROPERTIES LINK_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/private_kit.map)
add_executable(needs-private needs_private.c)
target_link_libraries(needs-private PRIVATE private_kit)

# The program of the host tests' service tables (LLD-12.2), which does what its arguments say.
include(${KAOS_SRC}/system/servers/sources.cmake)
set(P ${KAOS_SRC}/tests/h3/programs)
set(service ${P}/service.cpp ${P}/service_init.cpp ${P}/service_launch.cpp
  ${P}/service_servers.cpp ${P}/service_devices.cpp ${P}/service_virtio.cpp ${P}/service_generic.cpp
  ${P}/service_block.cpp ${L}/deviceclient/src/disk.cpp ${P}/service_net.cpp ${L}/deviceclient/src/network.cpp
  ${L}/deviceclient/src/deviceclient.cpp ${L}/deviceclient/src/device.cpp ${L}/launch/src/launch.cpp ${L}/imageload/src/client.cpp
  ${L}/imageload/src/error_text.cpp ${L}/logclient/src/logclient.cpp
  ${L}/debugclient/src/debugclient.cpp ${KAOS_SERVICE_SOURCES} ${KAOS_SRC}/lib/bootfs/src/boot.cpp
  ${KAOS_SRC}/lib/bootfs/src/tables.cpp ${L}/fs/src/session.cpp ${L}/fs/src/namespace.cpp)
# The file scenarios need libc++, which only the images of their own tests carry.
add_executable(service-files ${service} ${P}/service_files.cpp ${KAOS_FSCORE} ${KAOS_FSCORE_KEYS}
  ${L}/fsserver/src/service.cpp)
target_include_directories(service-files PRIVATE ${KAOS_FSCORE_INCLUDES})
add_executable(service ${service} ${P}/service_no_files.cpp)
foreach(t service service-files)
target_include_directories(${t} PRIVATE ${KAOS_SERVICE_INCLUDES} ${L}/launch/include ${L}/deviceclient/include
  ${KAOS_SRC}/kernel/include ${KAOS_SRC}/lib/bootfs/include ${KAOS_SRC}/lib/sync/include ${KAOS_SRC}/lib/ring/include
  ${KAOS_SRC}/tests/libs/fstest ${KAOS_SRC}/system/kits/support/headers ${L}/fs/include ${L}/fsserver/include)
target_compile_definitions(${t} PRIVATE KAOS_DIES=2)
target_compile_options(${t} PRIVATE -fno-exceptions -fno-rtti)
target_link_options(${t} PRIVATE -Wl,--gc-sections -Wl,--as-needed)
endforeach()

# A driver over libdriver, for QEMU's disk and random numbers; the control does not stop its device.
include(${KAOS_SRC}/system/drivers/driver.cmake)
kaos_driver(virtio-test ${P}/virtio.cpp)
kaos_driver(virtio-test-no-stop ${P}/virtio.cpp)
target_compile_definitions(virtio-test-no-stop PRIVATE KAOS_DRIVER_FLAW_NO_STOP)

# `abi.cast` (LLD-11.1 §8): a program, libbe, a small kit and an add-on, built as kits are. In the
# control the small kit's classes have no function out of line, and are not exported.
foreach(v "" "-no-key")
  add_library(abicast_kit${v} SHARED abicast_kit.cpp)
  add_library(abicast_addon${v} MODULE abicast_addon.cpp)
  add_executable(abicast${v} abicast.cpp)
  foreach(t abicast_kit abicast_addon abicast)
    target_compile_options(${t}${v} PRIVATE -fvisibility=hidden)
    target_link_libraries(${t}${v} PRIVATE be)
    if(v)
      target_compile_definitions(${t}${v} PRIVATE KAOS_ABICAST_NO_KEY=1)
    endif()
  endforeach()
  set_target_properties(abicast_kit${v} PROPERTIES NO_SONAME ON)
  target_link_options(abicast_kit${v} PRIVATE -Wl,-soname,libabicast_kit.so)
  set_target_properties(abicast_addon${v} PROPERTIES PREFIX lib)
  target_link_libraries(abicast_addon${v} PRIVATE abicast_kit${v})
  target_link_libraries(abicast${v} PRIVATE abicast_kit${v})
endforeach()
