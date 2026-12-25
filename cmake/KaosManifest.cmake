# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# kaos_manifest(target text): the program carries what `text` asks for (LLD-03.5 §3.1, §3.5), in a
# section that begins at a page: of a boot file the loader gives a slice.
include_guard(GLOBAL)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
function(kaos_manifest target text)
  set(rsrc ${CMAKE_CURRENT_BINARY_DIR}/${target}.rsrc)
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND ${Python3_EXECUTABLE} ${KAOS_SRC}/tools/mkmanifest ${text} ${rsrc}
    COMMAND ${CMAKE_OBJCOPY} --add-section .kaos.rsrc=${rsrc} --set-section-alignment .kaos.rsrc=4096
            $<TARGET_FILE:${target}>
    VERBATIM)
  set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS ${text} ${KAOS_SRC}/tools/mkmanifest)
endfunction()
