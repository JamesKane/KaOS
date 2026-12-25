# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The kits for KaOS (HLD-11 §3): so far libbe, with the parts of the Application Kit, the Support
# Kit, the Interface Kit and the Storage Kit that need no server.
include(${CMAKE_CURRENT_LIST_DIR}/sources.cmake)
set(CMAKE_SKIP_RPATH ON)

# What a kit exports is its list (LLD-11.1 §3.1); the script is made anew when the list changes.
function(kaos_kit_exports list script)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${list} ${KAOS_SRC}/tools/kit-abi)
  execute_process(COMMAND ${Python3_EXECUTABLE} ${KAOS_SRC}/tools/kit-abi script ${list} -o ${script}
    OUTPUT_VARIABLE said RESULT_VARIABLE bad)
  if(bad)
    message(FATAL_ERROR "${said}")
  endif()
endfunction()
set(KAOS_BE_EXPORTS ${CMAKE_CURRENT_LIST_DIR}/app/abi/libbe.exports)
set(KAOS_BE_SCRIPT ${CMAKE_BINARY_DIR}/kits/libbe.map)
kaos_kit_exports(${KAOS_BE_EXPORTS} ${KAOS_BE_SCRIPT})

function(kaos_libbe target to) # and definitions of a flaw, for the tests' controls
  add_library(${target} SHARED ${KAOS_BE_SOURCES})
  set_target_properties(${target} PROPERTIES OUTPUT_NAME be SUFFIX .so.1 NO_SONAME ON
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/kits/${to})
  target_compile_options(${target} PRIVATE -Wall -Wextra -Werror -Wweak-vtables -O2 -fvisibility=hidden
    -fvisibility-inlines-hidden
    -ffile-prefix-map=${KAOS_SRC}=/kaos)
  target_compile_definitions(${target} PRIVATE ${ARGN})
  target_include_directories(${target} PRIVATE ${KAOS_SRC}/lib/sync/include ${KAOS_SRC}/lib/ring/include
    ${KAOS_SRC}/system/runtime/startup/include ${KAOS_SRC}/system/kits/kernel/private
    ${KAOS_BE_STORAGE_INCLUDES} ${KAOS_BE_ROSTER_INCLUDES} ${KAOS_SRC}/kernel/include) # kstd, for the service headers
  target_link_options(${target} PRIVATE -Wl,-soname,libbe.so.1 -Wl,-Bsymbolic-functions
    -Wl,--version-script=${KAOS_BE_SCRIPT} -Wl,--no-undefined-version)
  set_target_properties(${target} PROPERTIES LINK_DEPENDS ${KAOS_BE_SCRIPT})
endfunction()
kaos_libbe(be files)
kaos_libbe(be_flaw_take flaws/take KAOS_BE_FLAW_TAKE)
kaos_libbe(be_flaw_no_way flaws/no-way KAOS_BE_FLAW_LOOPER=no_way)
kaos_libbe(be_flaw_noexcept flaws/noexcept KAOS_BE_FLAW_NOEXCEPT)
kaos_libbe(be_flaw_port_late flaws/port-late KAOS_BE_FLAW_TRANSPORT=port_late)

# check-kit-abi and check-headers (LLD-11.1 §5): the tool gets what the compiler got.
set(common --sysroot=${KAOS_SYSROOT} --target=riscv64-unknown-kaos -std=c++23 -fvisibility=hidden
  -fvisibility-inlines-hidden)
set(host -stdlib=libc++ -I${KAOS_SRC}/kernel/include)
foreach(dir IN LISTS KAOS_KIT_HEADERS)
  list(APPEND host -I${dir})
  if(NOT dir MATCHES "/kernel/") # libroot's, and in the sysroot
    list(APPEND common -I${dir})
    file(GLOB found CONFIGURE_DEPENDS ${dir}/*.h)
    list(APPEND headers ${found})
  else()
    file(GLOB kernel_headers CONFIGURE_DEPENDS ${dir}/*.h)
  endif()
endforeach()
set(private $<TARGET_PROPERTY:be,INCLUDE_DIRECTORIES>)
function(quoted var) # a list as JSON's
  list(JOIN ARGN "\", \"" joined)
  set(${var} "[\"${joined}\"]" PARENT_SCOPE)
endfunction()
quoted(headers_json ${headers})
quoted(alone_json ${kernel_headers})
quoted(sources_json ${KAOS_BE_SOURCES})
quoted(common_json ${common})
quoted(host_json ${host})
file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/kits/libbe.kit.json CONTENT "{
 \"lib\": \"libbe\", \"abi\": \"${CMAKE_CURRENT_LIST_DIR}/app/abi\",
 \"cxx\": \"${KAOS_TOOLCHAIN}/bin/clang++\",
 \"host_cxx\": \"${KAOS_LLVM_ROOT}/bin/clang++\",
 \"headers\": ${headers_json},
 \"alone\": ${alone_json},
 \"sources\": ${sources_json},
 \"objects\": [\"$<JOIN:$<TARGET_OBJECTS:be>,\", \">\"],
 \"flags\": ${common_json},
 \"private\": [\"-I$<JOIN:${private},\", \"-I>\"],
 \"host\": ${host_json}
}
")
set(kit_abi ${Python3_EXECUTABLE} ${KAOS_SRC}/tools/kit-abi)
set(description ${CMAKE_BINARY_DIR}/kits/libbe.kit.json)
kaos_add_check(check-kit-abi.libbe COMMAND ${kit_abi} check ${description}
  CONTROL ${kit_abi} check --control ${description} CONTROL_REASON "FAIL breaks: vtable .* 0 4 ")
kaos_add_check(check-headers.libbe COMMAND ${kit_abi} headers ${description}
  CONTROL ${kit_abi} headers --control ${description}
  CONTROL_REASON "Lonely.h does not stand alone: .*unknown type name 'int32'")
set(selftest ${Python3_EXECUTABLE} ${KAOS_SRC}/tools/check/kit-abi-selftest ${description})
foreach(part IN ITEMS rules classes exports same)
  kaos_add_check(kit-abi.${part} COMMAND ${selftest} ${part} CONTROL ${selftest} ${part} --control
    CONTROL_REASON "kit-abi.${part}: every row is wrong")
endforeach()
