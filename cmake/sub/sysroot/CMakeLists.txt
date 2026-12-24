# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The `sysroot` sub-build (LLD-10.5 §4.8): what a KaOS program is compiled and linked with, in
# KAOS_SYSROOT. The order is that of what each part needs:
#
#   llvm-libc     LLVM libc from the patched source: headers, and libc.a for libroot
#   builtins      compiler-rt's builtins, crtbegin and crtend
#   crt           crt1.o and crtS.o                                  system/runtime/crt
#   loader        runtime_loader, a static PIE of its own            system/runtime/runtime_loader
#   libroot       libroot.so.1, which wants the loader's symbols     system/runtime/libroot
#   cxx           libunwind, libc++abi, libc++, linked with libroot
#
# Libraries are built with their debug information and stripped into the sysroot; <build>/debug has
# the whole files.
cmake_minimum_required(VERSION 3.28)
# The sysroot is empty when the compiler is tried: it can compile, not link.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
project(KaOS-sysroot LANGUAGES C CXX ASM)

foreach(v KAOS_SRC KAOS_SYSROOT KAOS_TOOLCHAIN KAOS_LLVM_SRC KERNEL_CXX_HEADERS)
  if(NOT ${v})
    message(FATAL_ERROR "The sysroot sub-build is driven by the top-level CMakeLists.txt (${v} unset)")
  endif()
endforeach()
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
include(ExternalProject)
include(${KAOS_SRC}/cmake/KaosCommon.cmake)
enable_testing()

set(KAOS_SYSROOT_DEBUG ${CMAKE_BINARY_DIR}/debug)
file(MAKE_DIRECTORY ${KAOS_SYSROOT}/lib ${KAOS_SYSROOT}/headers/posix ${KAOS_SYSROOT_DEBUG})
execute_process(COMMAND ${CMAKE_C_COMPILER} --sysroot=${KAOS_SYSROOT} -print-resource-dir
  OUTPUT_VARIABLE KAOS_CLANG_RESOURCE_DIR OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)

# hdrgen reads YAML, which is not in Python's own library.
find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
set(KAOS_YAML_PYTHON "" CACHE FILEPATH "A Python that has PyYAML")
if(NOT KAOS_YAML_PYTHON)
  foreach(p IN ITEMS ${Python3_EXECUTABLE} /usr/bin/python3)
    execute_process(COMMAND ${p} -c "import yaml" RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
    if(rc EQUAL 0)
      set(KAOS_YAML_PYTHON ${p} CACHE FILEPATH "A Python that has PyYAML" FORCE)
      break()
    endif()
  endforeach()
  if(NOT KAOS_YAML_PYTHON)
    message(FATAL_ERROR "LLVM libc's header generator needs a Python 3 with PyYAML; set KAOS_YAML_PYTHON")
  endif()
endif()

# The patched source of the runtimes. A changed patch makes it again, here, at configuration.
set(KAOS_RUNTIMES_SRC ${CMAKE_BINARY_DIR}/src)
file(GLOB patches CONFIGURE_DEPENDS ${KAOS_SRC}/third_party/llvm-patches/*)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${patches} ${KAOS_SRC}/tools/llvm-kaos)
execute_process(
  COMMAND ${Python3_EXECUTABLE} ${KAOS_SRC}/tools/llvm-kaos source --src ${KAOS_LLVM_SRC} ${KAOS_RUNTIMES_SRC}
  COMMAND_ERROR_IS_FATAL ANY)

# LLVM libc's entrypoints and libroot's version script, from the one list of symbols.
set(KAOS_LIBROOT ${KAOS_SRC}/system/runtime/libroot)
set(KAOS_LIBROOT_CONFIG ${CMAKE_BINARY_DIR}/libroot-config)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  ${KAOS_LIBROOT}/symbols.txt ${KAOS_SRC}/tools/libroot-config)
execute_process(
  COMMAND ${Python3_EXECUTABLE} ${KAOS_SRC}/tools/libroot-config --symbols ${KAOS_LIBROOT}/symbols.txt
          --llvm-libc ${KAOS_RUNTIMES_SRC}/libc --out ${KAOS_LIBROOT_CONFIG}
  COMMAND_ERROR_IS_FATAL ANY)

# Paths in what is built name no build directory (HLD-12 §4.13).
set(KAOS_PREFIX_MAP
  -ffile-prefix-map=${KAOS_SRC}=/kaos -ffile-prefix-map=${CMAKE_BINARY_DIR}=/kaos-build
  -ffile-prefix-map=${KAOS_RUNTIMES_SRC}=/llvm) # the last that fits is taken
list(JOIN KAOS_PREFIX_MAP " " prefix_map)
set(llvm_args
  -G Ninja
  -DCMAKE_TOOLCHAIN_FILE=${KAOS_SRC}/cmake/toolchain-rv64-kaos.cmake
  -DKAOS_TOOLCHAIN=${KAOS_TOOLCHAIN} -DKAOS_SYSROOT=${KAOS_SYSROOT}
  -DCMAKE_BUILD_TYPE=Release
  "-DCMAKE_C_FLAGS_RELEASE=-O2 -g -DNDEBUG" "-DCMAKE_CXX_FLAGS_RELEASE=-O2 -g -DNDEBUG"
  -DCMAKE_INSTALL_PREFIX=${KAOS_SYSROOT}
  -DCMAKE_INSTALL_MESSAGE=NEVER
  -DLLVM_ENABLE_PER_TARGET_RUNTIME_DIR=OFF
  -DLLVM_DEFAULT_TARGET_TRIPLE=riscv64-unknown-kaos
  -DLLVM_INCLUDE_TESTS=OFF)

# LLVM libc looks for these at its configuration: a new one makes it configure again.
file(GLOB_RECURSE header_yaml CONFIGURE_DEPENDS ${KAOS_LIBROOT}/headers/*.yaml)
string(MD5 header_yaml "${header_yaml}")
ExternalProject_Add(llvm-libc
  SOURCE_DIR ${KAOS_RUNTIMES_SRC}/runtimes
  BINARY_DIR ${CMAKE_BINARY_DIR}/llvm-libc
  CMAKE_ARGS ${llvm_args}
    "-DCMAKE_CXX_FLAGS=${prefix_map}"
    -DCMAKE_INSTALL_INCLUDEDIR=headers/posix
    -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY
    -DLLVM_ENABLE_RUNTIMES=libc -DLLVM_LIBC_FULL_BUILD=ON
    -DLIBC_TARGET_TRIPLE=riscv64-unknown-kaos
    -DLIBC_KAOS_LAYER_DIR=${KAOS_LIBROOT}/os/llvm
    -DLIBC_CONFIG_PATH=${KAOS_LIBROOT_CONFIG}/llvm
    -DLIBC_EXTRA_HEADER_YAML_DIR=${KAOS_LIBROOT}/headers -DKAOS_HEADER_YAML=${header_yaml}
    -DLIBC_INCLUDE_BENCHMARKS=OFF -DLIBC_WNO_ERROR=ON
    -DPython3_EXECUTABLE=${KAOS_YAML_PYTHON}
  BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --target libc generate-libc-headers
  INSTALL_COMMAND ${CMAKE_COMMAND} --install <BINARY_DIR> --component libc-headers
  BUILD_BYPRODUCTS ${CMAKE_BINARY_DIR}/llvm-libc/libc/lib/libc.a
  BUILD_ALWAYS ON)

# The kernel's ABI, libroot's own headers and the kits', beside LLVM libc's.
set(kit_headers "")
foreach(kit IN ITEMS app interface kernel storage support)
  list(APPEND kit_headers COMMAND ${CMAKE_COMMAND} -E copy_directory
    ${KAOS_SRC}/system/kits/${kit}/headers ${KAOS_SYSROOT}/headers/${kit})
endforeach()
file(GLOB_RECURSE plain_headers CONFIGURE_DEPENDS ${KAOS_LIBROOT}/include/*.h ${KAOS_SRC}/kernel/include/kaos/abi/*.h
  ${KAOS_SRC}/system/kits/*/headers/*.h)
add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/headers.stamp
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${KAOS_LIBROOT}/include ${KAOS_SYSROOT}/headers/posix
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${KAOS_SRC}/kernel/include/kaos/abi ${KAOS_SYSROOT}/headers/kaos/abi
  ${kit_headers}
  COMMAND ${CMAKE_COMMAND} -E touch ${CMAKE_BINARY_DIR}/headers.stamp
  DEPENDS ${plain_headers} VERBATIM)
add_custom_target(sysroot-headers DEPENDS ${CMAKE_BINARY_DIR}/headers.stamp)
add_dependencies(sysroot-headers llvm-libc)

set(builtins_lib ${CMAKE_BINARY_DIR}/builtins/lib/kaos)
ExternalProject_Add(builtins
  SOURCE_DIR ${KAOS_RUNTIMES_SRC}/compiler-rt/lib/builtins
  BINARY_DIR ${CMAKE_BINARY_DIR}/builtins
  CMAKE_ARGS ${llvm_args}
    "-DCMAKE_C_FLAGS=-ffreestanding ${prefix_map}" "-DCMAKE_ASM_FLAGS=${prefix_map}"
    -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY
    -DCOMPILER_RT_DEFAULT_TARGET_ONLY=ON -DCMAKE_C_COMPILER_TARGET=riscv64-unknown-kaos
    -DCOMPILER_RT_BAREMETAL_BUILD=ON -DCOMPILER_RT_HAS_INITFINI_ARRAY=ON
    -DCOMPILER_RT_CRT_USE_EH_FRAME_REGISTRY=OFF
  INSTALL_COMMAND
    ${CMAKE_COMMAND} -E copy_if_different ${builtins_lib}/libclang_rt.builtins-riscv64.a
      ${KAOS_SYSROOT}/lib/libclang_rt.builtins.a
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${builtins_lib}/clang_rt.crtbegin-riscv64.o
      ${KAOS_SYSROOT}/lib/clang_rt.crtbegin.o
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${builtins_lib}/clang_rt.crtend-riscv64.o
      ${KAOS_SYSROOT}/lib/clang_rt.crtend.o
  BUILD_BYPRODUCTS ${KAOS_SYSROOT}/lib/libclang_rt.builtins.a)

# Our own C and C++: these flags, and until libc++ is there the kernel's freestanding headers.
set(KAOS_SYSTEM_FLAGS
  -Wall -Wextra -Werror -Wshadow -Wconversion -Wno-sign-conversion -Wimplicit-fallthrough
  -Wundef -Wdate-time -fno-common -O2 -g ${KAOS_PREFIX_MAP})
set(KAOS_SYSTEM_CXX_FLAGS -fno-exceptions -fno-rtti -fno-threadsafe-statics)
set(KAOS_FREESTANDING_CXX
  "SHELL:-isystem ${KERNEL_CXX_HEADERS}/include/c++/v1" "SHELL:-isystem ${KAOS_SRC}/kernel/include/libc-min"
  "SHELL:-isystem ${KAOS_CLANG_RESOURCE_DIR}/include")

# kaos_stage(<target> <file name in lib/>): the stripped file in the sysroot, the whole one beside.
function(kaos_stage target name)
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:${target}> ${KAOS_SYSROOT_DEBUG}/${name}
    COMMAND ${CMAKE_STRIP} --strip-all -o ${KAOS_SYSROOT}/lib/${name} $<TARGET_FILE:${target}>
    BYPRODUCTS ${KAOS_SYSROOT}/lib/${name} VERBATIM)
endfunction()

add_subdirectory(${KAOS_SRC}/system/runtime/crt ${CMAKE_BINARY_DIR}/crt)
add_subdirectory(${KAOS_SRC}/system/runtime/runtime_loader ${CMAKE_BINARY_DIR}/runtime_loader)
add_subdirectory(${KAOS_LIBROOT} ${CMAKE_BINARY_DIR}/libroot)

# The C++ runtime. The driver names its three libraries itself, so no linker script.
set(cxx_strip "")
foreach(l IN ITEMS libunwind.so.1.0 libc++abi.so.1.0 libc++.so.1.0)
  list(APPEND cxx_strip
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_BINARY_DIR}/cxx/lib/${l} ${KAOS_SYSROOT_DEBUG}/${l}
    COMMAND ${CMAKE_STRIP} --strip-all -o ${KAOS_SYSROOT}/lib/${l} ${CMAKE_BINARY_DIR}/cxx/lib/${l})
endforeach()
ExternalProject_Add(cxx
  SOURCE_DIR ${KAOS_RUNTIMES_SRC}/runtimes
  BINARY_DIR ${CMAKE_BINARY_DIR}/cxx
  LIST_SEPARATOR |
  CMAKE_ARGS ${llvm_args}
    "-DCMAKE_C_FLAGS=${prefix_map}" "-DCMAKE_CXX_FLAGS=${prefix_map} -ftls-model=initial-exec"
    -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY
    -DLLVM_ENABLE_RUNTIMES=libunwind|libcxxabi|libcxx
    -DLIBUNWIND_ENABLE_SHARED=ON -DLIBUNWIND_ENABLE_STATIC=OFF -DLIBUNWIND_INCLUDE_TESTS=OFF
    -DLIBUNWIND_USE_COMPILER_RT=ON -DLIBUNWIND_INSTALL_INCLUDE_DIR=headers
    -DLIBCXXABI_ENABLE_SHARED=ON -DLIBCXXABI_ENABLE_STATIC=OFF -DLIBCXXABI_INCLUDE_TESTS=OFF
    -DLIBCXXABI_USE_LLVM_UNWINDER=ON -DLIBCXXABI_USE_COMPILER_RT=ON
    -DLIBCXXABI_INSTALL_INCLUDE_DIR=headers/c++/v1
    -DLIBCXX_ENABLE_SHARED=ON -DLIBCXX_ENABLE_STATIC=OFF -DLIBCXX_INCLUDE_TESTS=OFF
    -DLIBCXX_INCLUDE_BENCHMARKS=OFF -DLIBCXX_INCLUDE_DOCS=OFF
    -DLIBCXX_CXX_ABI=libcxxabi -DLIBCXX_USE_COMPILER_RT=ON -DLIBCXX_ENABLE_ABI_LINKER_SCRIPT=OFF
    -DLIBCXX_HAS_PTHREAD_API=ON -DLIBCXX_ENABLE_FILESYSTEM=ON -DLIBCXX_ENABLE_LOCALIZATION=ON
    -DLIBCXX_HAS_ATOMIC_LIB=OFF -DLIBCXX_HAS_RT_LIB=OFF -DLIBCXX_HAS_PTHREAD_LIB=OFF
    -DLIBCXX_ENABLE_TIME_ZONE_DATABASE=OFF -DLIBCXX_HARDENING_MODE=none
    -DLIBCXX_INSTALL_INCLUDE_DIR=headers/c++/v1
  INSTALL_COMMAND ${CMAKE_COMMAND} --install <BINARY_DIR> ${cxx_strip}
    COMMAND ${CMAKE_COMMAND} -E rm -rf ${KAOS_SYSROOT}/headers/mach-o # libunwind's, for another system
  DEPENDS root
  BUILD_ALWAYS ON)

# hdrgen's own tests, with patch 0008's.
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/hdrgen-test)
get_filename_component(yaml_python_dir ${KAOS_YAML_PYTHON} DIRECTORY)
add_test(NAME patches.hdrgen
  COMMAND ${CMAKE_COMMAND} -E env --modify PATH=path_list_prepend:${yaml_python_dir}
          ${KAOS_YAML_PYTHON} ${KAOS_RUNTIMES_SRC}/libc/utils/hdrgen/tests/test_integration.py
          --output_dir ${CMAKE_BINARY_DIR}/hdrgen-test)
set_tests_properties(patches.hdrgen PROPERTIES LABELS check)

# What a sysroot promises (LLD-10.5 §8, LLD-10.1 §8).
function(sysroot_check name what reason)
  set(check ${Python3_EXECUTABLE} ${KAOS_SRC}/tools/check/check-sysroot ${what}
    --toolchain ${KAOS_TOOLCHAIN} --sysroot ${KAOS_SYSROOT})
  kaos_add_check(${name} COMMAND ${check} CONTROL ${check} --control CONTROL_REASON "${reason}")
endfunction()
sysroot_check(check-libroot-symbols symbols "libroot.so.1 exports printf, which no list has")
sysroot_check(check-self-reloc self-reloc "R_RISCV_JUMP_SLOT, not a relative relocation")
sysroot_check(check-toolchain-link link "undefined symbol: fork")
sysroot_check(driver.line driver-line "FAIL driver line: C program")
sysroot_check(check-headers headers "needs-stddef.h. as c: .*size_t")
sysroot_check(check-libroot-abi abi "duplicate case value")
