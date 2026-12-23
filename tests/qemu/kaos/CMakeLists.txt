# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# Programs for the QEMU tests that have a libroot (LLD-10.5 §8); `launcher` starts them. Their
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
  add_executable(${t} libroot.cpp ${KAOS_SRC}/system/runtime/libroot/os/errors.cpp)
  target_compile_definitions(${t} PRIVATE _KAOS_SOURCE)
  target_include_directories(${t} PRIVATE ${KAOS_SRC}/system/runtime/libroot/os)
endforeach()
target_compile_definitions(libroot-status PRIVATE KAOS_ROOT_FLAW_STATUS=1)
