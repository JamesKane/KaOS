# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# crt1.o and crtS.o (LLD-10.5 §4.4), under the names the driver looks for.
add_library(crt OBJECT crt1.S crtS.S check.cpp)
target_include_directories(crt PRIVATE ${KAOS_SRC}/kernel/include)
target_compile_options(crt PRIVATE ${KAOS_PREFIX_MAP}
  $<$<COMPILE_LANGUAGE:CXX>:-nostdlibinc> $<$<COMPILE_LANGUAGE:CXX>:-ffreestanding>)
foreach(o crt1 crtS)
  add_custom_command(OUTPUT ${KAOS_SYSROOT}/lib/${o}.o
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/crt.dir/${o}.S.o ${KAOS_SYSROOT}/lib/${o}.o
    DEPENDS crt $<TARGET_OBJECTS:crt> VERBATIM)
  list(APPEND installed ${KAOS_SYSROOT}/lib/${o}.o)
endforeach()
add_custom_target(crt-objects ALL DEPENDS ${installed})
