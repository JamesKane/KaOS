# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# kaos_driver(<name> <source>...): a program over libdriver (LLD-05.2 §4.6), which needs no library
# but libroot. run() makes the driver's one object before there is a second thread, so its statics
# have no guards.
include(${KAOS_SRC}/system/servers/sources.cmake)

function(kaos_driver name)
  add_executable(${name} ${ARGN} ${L}/driver/src/device.cpp ${L}/driver/src/loop.cpp
    ${L}/driver/src/provider_server.cpp ${L}/driver/src/generic_server.cpp ${L}/driver/src/sys_platform.cpp
    ${L}/logclient/src/logclient.cpp ${KAOS_SERVICE_SOURCES} ${KAOS_SRC}/lib/fdt/src/fdt.cpp
    ${KAOS_SRC}/lib/bootfs/src/boot.cpp ${KAOS_SRC}/lib/bootfs/src/tables.cpp)
  target_include_directories(${name} PRIVATE ${KAOS_SERVICE_INCLUDES} ${L}/driver/include
    ${L}/virtio/include ${KAOS_SRC}/lib/ring/include ${KAOS_SRC}/kernel/include ${KAOS_SRC}/lib/bootfs/include
    ${KAOS_SRC}/lib/fdt/include ${KAOS_SRC}/lib/sync/include)
  target_compile_options(${name} PRIVATE -Wall -Wextra -Werror -O2 -fno-exceptions -fno-rtti
    -fno-threadsafe-statics -ffile-prefix-map=${KAOS_SRC}=/kaos)
  target_link_options(${name} PRIVATE -Wl,--gc-sections -Wl,--as-needed)
endfunction()
