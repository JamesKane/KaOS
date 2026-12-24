# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The kits for KaOS (HLD-11 §3): so far libbe, with the parts of the Application Kit, the Support
# Kit, the Interface Kit and the Storage Kit that need no server.
include(${CMAKE_CURRENT_LIST_DIR}/sources.cmake)
set(CMAKE_SKIP_RPATH ON)

function(kaos_libbe target to) # and definitions of a flaw, for the tests' controls
  add_library(${target} SHARED ${KAOS_BE_SOURCES})
  set_target_properties(${target} PROPERTIES OUTPUT_NAME be SUFFIX .so.1 NO_SONAME ON
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/kits/${to})
  target_compile_options(${target} PRIVATE -Wall -Wextra -Werror -Wweak-vtables -O2 -fvisibility=hidden
    -ffile-prefix-map=${KAOS_SRC}=/kaos)
  target_compile_definitions(${target} PRIVATE ${ARGN})
  target_include_directories(${target} PRIVATE ${KAOS_SRC}/lib/sync/include ${KAOS_SRC}/lib/ring/include
    ${KAOS_SRC}/system/runtime/startup/include ${KAOS_SRC}/system/kits/kernel/private)
  target_link_options(${target} PRIVATE -Wl,-soname,libbe.so.1 -Wl,-Bsymbolic-functions)
endfunction()
kaos_libbe(be files)
kaos_libbe(be_flaw_take flaws/take KAOS_BE_FLAW_TAKE)
kaos_libbe(be_flaw_no_way flaws/no-way KAOS_BE_FLAW_LOOPER=no_way)
kaos_libbe(be_flaw_noexcept flaws/noexcept KAOS_BE_FLAW_NOEXCEPT)
kaos_libbe(be_flaw_port_late flaws/port-late KAOS_BE_FLAW_TRANSPORT=port_late)
