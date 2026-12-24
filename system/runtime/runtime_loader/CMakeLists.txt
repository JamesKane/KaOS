# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# runtime_loader (LLD-10.5 §4.6): a static PIE that relocates itself, so without a stack guard and
# with nothing of libroot's. libroot links with it for the names of §5.1.
function(add_loader name)
  add_executable(${name} start.S exports.cpp heap.cpp kaos.cpp linker.cpp self.cpp
    ${KAOS_SRC}/system/libs/imageload/src/client.cpp
    ${KAOS_SRC}/system/libs/imageload/src/error_text.cpp
    ${KAOS_SRC}/system/libs/fs/src/namespace.cpp ${KAOS_SRC}/system/libs/fs/src/session.cpp
    ${KAOS_SRC}/system/runtime/startup/src/startup.cpp
    ${KAOS_SRC}/lib/elf/src/elf.cpp
    ${KAOS_SRC}/kernel/core/libc/string.cpp)
  target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/freestanding ${KAOS_SRC}/system/libs/fs/include
    ${KAOS_SRC}/system/libs/service/include ${KAOS_SRC}/lib/ring/include
    ${KAOS_SRC}/kernel/include ${KAOS_SRC}/lib/elf/include ${KAOS_SRC}/lib/bootfs/include
    ${KAOS_SRC}/lib/sync/include ${KAOS_SRC}/system/libs/imageload/include
    ${KAOS_SRC}/system/runtime/startup/include ${KAOS_LIBROOT}/include)
  target_compile_options(${name} PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:${KAOS_SYSTEM_FLAGS}> $<$<COMPILE_LANGUAGE:CXX>:${KAOS_SYSTEM_CXX_FLAGS}>
    -ffreestanding -nostdlibinc -fPIE -fvisibility=hidden -fno-stack-protector)
  target_compile_options(${name} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:${KAOS_FREESTANDING_CXX}>)
  target_compile_definitions(${name} PRIVATE ${ARGN})
  target_link_options(${name} PRIVATE -nostdlib -static-pie -Wl,-soname,runtime_loader.so.1
    -Wl,--export-dynamic -Wl,--defsym=__kaos_isa_need=0x7)
endfunction()
set_source_files_properties(${KAOS_SRC}/kernel/core/libc/string.cpp PROPERTIES COMPILE_OPTIONS "-fno-builtin")

add_loader(runtime_loader)
kaos_stage(runtime_loader runtime_loader)
add_custom_command(TARGET runtime_loader POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${KAOS_SYSROOT}/lib/runtime_loader
          ${KAOS_SYSROOT}/lib/runtime_loader.so.1
  BYPRODUCTS ${KAOS_SYSROOT}/lib/runtime_loader.so.1 VERBATIM)

# The controls of the QEMU tests `dlopen` and `ifunc`.
add_loader(runtime_loader_surplus KAOS_RLD_FLAW_NO_SURPLUS)
add_loader(runtime_loader_ifunc KAOS_RLD_FLAW_IFUNC_EARLY)
set_target_properties(runtime_loader_surplus runtime_loader_ifunc PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/flaws)
