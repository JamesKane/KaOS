# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# libroot.so.1 (LLD-10.1 §4.1): LLVM libc's objects, KaOS's layer, the parts taken from FreeBSD,
# Scudo and the compiler's builtins. symbols.txt says what it exports and is the version script.
set(headers ${KAOS_SYSROOT}/headers/posix)
file(GLOB_RECURSE layer CONFIGURE_DEPENDS os/*.cpp)
list(FILTER layer EXCLUDE REGEX "/os/llvm/") # compiled within LLVM libc
function(root_layer name)
  add_library(${name} OBJECT ${layer} ${KAOS_SRC}/system/runtime/startup/src/startup.cpp
    ${KAOS_SRC}/system/libs/fs/src/namespace.cpp ${KAOS_SRC}/system/libs/fs/src/session.cpp
    # To start other programs.
    ${KAOS_SRC}/system/libs/launch/src/launch.cpp ${KAOS_SRC}/system/libs/imageload/src/client.cpp
    ${KAOS_SRC}/system/libs/logclient/src/logclient.cpp
    ${KAOS_SRC}/system/libs/debugclient/src/debugclient.cpp)
  target_compile_definitions(${name} PRIVATE _KAOS_SOURCE ${ARGN})
  target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/os ${KAOS_SRC}/kernel/include
    ${KAOS_SRC}/lib/bootfs/include ${KAOS_SRC}/system/runtime/startup/include ${KAOS_SRC}/lib/sync/include
    ${KAOS_SRC}/system/kits/kernel/private ${KAOS_SRC}/system/libs/fs/include
    ${KAOS_SRC}/system/libs/service/include ${KAOS_SRC}/lib/ring/include ${KAOS_SRC}/lib/pipe/include
    ${KAOS_SRC}/system/libs/pty/include
    ${KAOS_SRC}/system/libs/launch/include ${KAOS_SRC}/system/libs/imageload/include
    ${KAOS_SRC}/system/libs/logclient/include ${KAOS_SRC}/system/libs/debugclient/include)
  target_compile_options(${name} PRIVATE ${KAOS_SYSTEM_FLAGS} ${KAOS_SYSTEM_CXX_FLAGS}
    -ftls-model=initial-exec -fstack-protector-strong -nostdinc
    "SHELL:-isystem ${KERNEL_CXX_HEADERS}/include/c++/v1" "SHELL:-isystem ${headers}"
    "SHELL:-isystem ${KAOS_SYSROOT}/headers/kernel" "SHELL:-isystem ${KAOS_SYSROOT}/headers/support"
    "SHELL:-isystem ${KAOS_CLANG_RESOURCE_DIR}/include")
  add_dependencies(${name} sysroot-headers)
endfunction()
root_layer(root_layer)
# The controls of libroot's mmap and signals and of `kernelkit`'s kills.
root_layer(root_layer_forgetful KAOS_ROOT_FLAW_FORGETFUL KAOS_ROOT_FLAW_TORN_CLOCK KAOS_ROOT_FLAW_ONE_CONTEXT
  KAOS_ROOT_FLAW_SECOND_FAULT "KAOS_ROOT_SYNC_FLAWS=.not_undone = true")
root_layer(root_layer_registers KAOS_ROOT_FLAW_THIRTY_REGISTERS KAOS_ROOT_FLAW_ENTERING_STAYS
  KAOS_ROOT_FLAW_SIGNAL_GIVEN KAOS_ROOT_FLAW_COUNTED_TWICE)
root_layer(root_layer_children KAOS_ROOT_FLAW_LIST_FORGOTTEN KAOS_ROOT_FLAW_KEEPS_GROUP
  KAOS_ROOT_FLAW_PAGE_KEPT KAOS_ROOT_FLAW_OWN_DOMAIN)
root_layer(root_layer_pipes KAOS_ROOT_FLAW_FILES_KEPT KAOS_ROOT_FLAW_POLL_DEAF
  KAOS_ROOT_FLAW_LIMIT_SHOWN KAOS_ROOT_FLAW_SHELL_TOO)

# FreeBSD's files keep their own style and warnings; compat/ stands for what is around them there.
set(B ${CMAKE_CURRENT_SOURCE_DIR}/freebsd)
function(root_freebsd name)
  cmake_parse_arguments(F "" "" "SOURCES;OPTIONS" ${ARGN})
  add_library(${name} OBJECT ${F_SOURCES})
  set_target_properties(${name} PROPERTIES C_STANDARD 17 C_EXTENSIONS ON)
  target_include_directories(${name} PRIVATE ${B}/compat ${B}/tzcode ${B}/stdtime ${B}/msun/src
    ${B}/msun/ld128 ${B}/msun/bsdsrc)
  target_compile_options(${name} PRIVATE -O2 -g ${KAOS_PREFIX_MAP} -ftls-model=initial-exec
    -fstack-protector-strong -nostdlibinc "SHELL:-isystem ${headers}" "SHELL:-include ${B}/compat/compat.h"
    -Wall -Werror -Wno-sign-compare -Wno-unused-function -Wno-unused-variable
    -Wno-unused-but-set-variable -Wno-parentheses -Wno-unknown-pragmas -Wno-missing-braces
    ${F_OPTIONS})
  add_dependencies(${name} sysroot-headers)
endfunction()
file(GLOB freebsd_libc CONFIGURE_DEPENDS ${B}/gen/*.c ${B}/stdlib/*.c ${B}/compat/*.c)
root_freebsd(root_freebsd_libc OPTIONS -DPOSIX_MISTAKE SOURCES ${freebsd_libc}
  ${B}/regex/regcomp.c ${B}/regex/regerror.c ${B}/regex/regexec.c ${B}/regex/regfree.c)
file(GLOB freebsd_time CONFIGURE_DEPENDS ${B}/tzcode/*.c ${B}/stdtime/*.c)
root_freebsd(root_freebsd_time SOURCES ${freebsd_time}
  OPTIONS "SHELL:-include ${B}/tzcode/tzconfig.h" -DALL_STATE -DTHREAD_SAFE -DSUPPORT_POSIX2008
          -Wno-tautological-constant-out-of-range-compare)
file(GLOB freebsd_math CONFIGURE_DEPENDS ${B}/msun/src/*.c ${B}/msun/ld128/*.c)
list(FILTER freebsd_math EXCLUDE REGEX "/(tgamma128)\\.c$") # b_tgammal.c includes it
root_freebsd(root_freebsd_math SOURCES ${freebsd_math} ${B}/msun/bsdsrc/b_tgamma.c)

# malloc. Its thread data is the shared registry's one word, which initial-exec reaches.
set(scudo ${KAOS_RUNTIMES_SRC}/compiler-rt/lib/scudo/standalone)
set(scudo_sources "")
foreach(f checksum common crc32_hw flags_parser flags kaos mem_map mem_map_kaos release report
          report_linux string_utils timing wrappers_c)
  list(APPEND scudo_sources ${scudo}/${f}.cpp)
endforeach()
add_library(root_scudo OBJECT ${scudo_sources})
set_target_properties(root_scudo PROPERTIES CXX_STANDARD 20)
target_include_directories(root_scudo PRIVATE ${scudo} ${scudo}/include ${KAOS_RUNTIMES_SRC}/compiler-rt/lib
  ${KAOS_SRC}/kernel/include)
target_compile_options(root_scudo PRIVATE -O2 -g ${KAOS_PREFIX_MAP} ${KAOS_SYSTEM_CXX_FLAGS} -nostdinc++
  -fvisibility=hidden -ftls-model=initial-exec -fstack-protector-strong -nostdlibinc
  "SHELL:-isystem ${headers}" -Wall -Wextra -Werror)
add_dependencies(root_scudo sysroot-headers)

function(root_library name)
  add_library(${name} SHARED $<TARGET_OBJECTS:${ARGN}> $<TARGET_OBJECTS:root_freebsd_libc>
    $<TARGET_OBJECTS:root_freebsd_time> $<TARGET_OBJECTS:root_freebsd_math> $<TARGET_OBJECTS:root_scudo>)
  set_target_properties(${name} PROPERTIES LINKER_LANGUAGE CXX OUTPUT_NAME root SUFFIX .so.1 NO_SONAME ON
    LINK_DEPENDS "${KAOS_LIBROOT_CONFIG}/libroot.map;${CMAKE_BINARY_DIR}/llvm-libc/libc/lib/libc.a")
  add_dependencies(${name} llvm-libc builtins crt-objects runtime_loader)
  # -nostdlib: the driver would add the library itself. What it leaves out is given by hand.
  target_link_options(${name} PRIVATE -nostdlib -Wl,-soname,libroot.so.1 -Wl,-Bsymbolic-functions
    -Wl,--version-script=${KAOS_LIBROOT_CONFIG}/libroot.map -Wl,--defsym=__kaos_isa_need=0x7)
  target_link_libraries(${name} PRIVATE ${KAOS_SYSROOT}/lib/crtS.o
    -Wl,--whole-archive ${CMAKE_BINARY_DIR}/llvm-libc/libc/lib/libc.a -Wl,--no-whole-archive
    ${KAOS_SYSROOT}/lib/libclang_rt.builtins.a ${KAOS_SYSROOT}/lib/runtime_loader.so.1)
endfunction()
root_library(root root_layer)
root_library(root_forgetful root_layer_forgetful)
set_target_properties(root_forgetful PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/flaws)
root_library(root_registers root_layer_registers)
set_target_properties(root_registers PROPERTIES LIBRARY_OUTPUT_DIRECTORY
  ${CMAKE_BINARY_DIR}/flaws/registers)
root_library(root_children root_layer_children)
set_target_properties(root_children PROPERTIES LIBRARY_OUTPUT_DIRECTORY
  ${CMAKE_BINARY_DIR}/flaws/children)
root_library(root_pipes root_layer_pipes)
set_target_properties(root_pipes PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/flaws/pipes)
kaos_stage(root libroot.so.1)

# -lroot, and the names other systems have for its parts (LLD-10.5 §2.2).
file(CONFIGURE OUTPUT ${KAOS_SYSROOT}/lib/libroot.so
  CONTENT "/* The dlopen family is the loader's. */\nINPUT(libroot.so.1 AS_NEEDED(runtime_loader.so.1))\n")
foreach(l c m pthread dl)
  file(CONFIGURE OUTPUT ${KAOS_SYSROOT}/lib/lib${l}.so CONTENT "INPUT(-lroot)\n")
endforeach()
