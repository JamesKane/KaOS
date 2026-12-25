# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# libsys-host's programs and tests (LLD-12.2 §5.2):
#   kaos_host_program(<name> SOURCES <src...> [LIBS <lib...>] [DEFINES <def...>])
#     programs/<name>, which a SysHost starts, and stubs/<name>, which stands for it in an image
#   kaos_host_server(<name> SOURCES <src...> [INCLUDES <dir...>] [LIBS <lib...>] [DEFINES <def...>])
#     the same for a program that `init` or a launcher starts: its stub is one that the loader takes.
#   kaos_add_h3(<exe> SOURCES <src...> PROGRAMS <program...> [LIBS <lib...>] [DEFINES <def...>])
#     a ktest executable over SysHost, one CTest test a suite, labelled h3
#   kaos_h3_control(<exe> <name> <suite> <case> <regex>)
#     the case, with KAOS_H3_FLAW=<name> set, must fail and say so
include_guard(GLOBAL)

set(KAOS_HOST_PROGRAMS ${CMAKE_BINARY_DIR}/programs)
set(KAOS_HOST_STUBS ${CMAKE_BINARY_DIR}/stubs)
file(MAKE_DIRECTORY ${KAOS_HOST_PROGRAMS} ${KAOS_HOST_STUBS})
set(KAOS_SYSHOST_WINDOW 0x200000000000)
# The sanitizers' runtimes are shared objects, so that an address tells KaOS code from theirs (§4.6).
set(KAOS_HOST_PROGRAM_LINK "")
if(KAOS_HOST_SANITIZE)
  execute_process(COMMAND ${CMAKE_CXX_COMPILER} -print-runtime-dir
    OUTPUT_VARIABLE rtdir OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
  set(KAOS_HOST_PROGRAM_LINK -shared-libsan -Wl,-rpath,${rtdir})
  if(KAOS_HOST_SANITIZE MATCHES "thread")
    set(KAOS_SYSHOST_WINDOW 0x10000000000)
  endif()
endif()

function(kaos_host_program name)
  cmake_parse_arguments(P "PIE" "MANIFEST" "SOURCES;LIBS;DEFINES;INCLUDES" ${ARGN})
  set(base ${KAOS_SYSHOST_WINDOW})
  if(P_PIE)
    set(base pie)
  endif()
  add_executable(prog_${name} ${P_SOURCES})
  target_include_directories(prog_${name} PRIVATE ${P_INCLUDES})
  target_link_libraries(prog_${name} PRIVATE kaos_syshost_program ${P_LIBS})
  target_link_options(prog_${name} PRIVATE ${KAOS_HOST_PROGRAM_LINK})
  target_compile_definitions(prog_${name} PRIVATE ${P_DEFINES})
  target_compile_options(prog_${name} PRIVATE -falign-functions=16) # the ABI wants an even pc
  set_target_properties(prog_${name} PROPERTIES OUTPUT_NAME ${name}
    RUNTIME_OUTPUT_DIRECTORY ${KAOS_HOST_PROGRAMS})
  set(rsrc "")
  if(P_MANIFEST) # what it asks for (LLD-03.5 §3.1)
    set(rsrc ${CMAKE_CURRENT_BINARY_DIR}/${name}.rsrc)
    add_custom_command(OUTPUT ${rsrc}
      COMMAND ${Python3_EXECUTABLE} ${KAOS_SRC}/tools/mkmanifest ${P_MANIFEST} ${rsrc}
      DEPENDS ${KAOS_SRC}/tools/mkmanifest ${P_MANIFEST} VERBATIM)
  endif()
  add_custom_command(OUTPUT ${KAOS_HOST_STUBS}/${name}
    COMMAND ${Python3_EXECUTABLE} ${KAOS_SRC}/tools/mkhoststub ${name} ${base}
            ${KAOS_HOST_STUBS}/${name} ${rsrc}
    DEPENDS ${KAOS_SRC}/tools/mkhoststub ${rsrc} VERBATIM)
  add_custom_target(stub_${name} DEPENDS ${KAOS_HOST_STUBS}/${name})
  add_dependencies(prog_${name} stub_${name})
  set_property(GLOBAL APPEND PROPERTY KAOS_HOST_PROGRAM_LIST prog_${name})
endfunction()

# Another stub of `program`, with what `text` asks for: a file of that program under another name.
function(kaos_host_stub name program text)
  set(rsrc ${CMAKE_CURRENT_BINARY_DIR}/${name}.rsrc)
  add_custom_command(OUTPUT ${KAOS_HOST_STUBS}/${name}
    COMMAND ${Python3_EXECUTABLE} ${KAOS_SRC}/tools/mkmanifest ${text} ${rsrc}
    COMMAND ${Python3_EXECUTABLE} ${KAOS_SRC}/tools/mkhoststub ${program} pie ${KAOS_HOST_STUBS}/${name} ${rsrc}
    DEPENDS ${KAOS_SRC}/tools/mkhoststub ${KAOS_SRC}/tools/mkmanifest ${text} VERBATIM)
  add_custom_target(stub_${name} DEPENDS ${KAOS_HOST_STUBS}/${name})
  add_dependencies(prog_${program} stub_${name})
endfunction()

function(kaos_host_server name)
  kaos_host_program(${name} PIE ${ARGN})
endfunction()

function(kaos_add_h3 exe) # ALONE: kaos_add_ktest's
  cmake_parse_arguments(H "ALONE" "" "SOURCES;PROGRAMS;LIBS;DEFINES" ${ARGN})
  set(alone "")
  if(H_ALONE)
    set(alone ALONE)
  endif()
  kaos_add_ktest(${exe} SOURCES ${H_SOURCES} LIBS kaos_syshost ${H_LIBS} LABELS h3 ${alone})
  target_compile_definitions(${exe} PRIVATE ${H_DEFINES})
  foreach(p IN LISTS H_PROGRAMS)
    add_dependencies(${exe} prog_${p})
  endforeach()
endfunction()

function(kaos_h3_control exe name suite case regex) # OFTEN: a command that repeats it
  cmake_parse_arguments(C "" "" "OFTEN" ${ARGN})
  add_test(NAME ${exe}.control-${name} COMMAND ${C_OFTEN} $<TARGET_FILE:${exe}> --suite ${suite} --case ${case})
  set_tests_properties(${exe}.control-${name} PROPERTIES LABELS "ktest;h3"
    ENVIRONMENT "KAOS_H3_FLAW=${name}" PASS_REGULAR_EXPRESSION "${regex}")
endfunction()
