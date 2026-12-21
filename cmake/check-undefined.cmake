# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# cmake -DNM=<llvm-nm> -DLIB=<archive> -P check-undefined.cmake
# Fails if the kernel archive references a symbol the kernel will not define: anything but its
# own symbols, kstd's memcpy/memmove/memset/memcmp/strlen and the stack protector's guard
# (LLD-12.6 §4.3; check-kernel-symbols does this on the linked kernel from M1.entry).
execute_process(COMMAND ${NM} -u --no-sort ${LIB} OUTPUT_VARIABLE out RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "llvm-nm failed on ${LIB}")
endif()
execute_process(COMMAND ${NM} --defined-only -j ${LIB} OUTPUT_VARIABLE defined)
string(REPLACE "\n" ";" defined "${defined}")
string(REPLACE "\n" ";" lines "${out}")
set(allowed memcpy memmove memset memcmp strlen __stack_chk_guard __stack_chk_fail)
set(bad "")
foreach(l IN LISTS lines)
  string(STRIP "${l}" l)
  if(l STREQUAL "" OR l MATCHES ":$")
    continue()
  endif()
  string(REGEX REPLACE "^U +" "" sym "${l}")
  if(sym IN_LIST allowed OR sym IN_LIST defined)
    continue()
  endif()
  list(APPEND bad "${sym}")
endforeach()
if(bad)
  list(REMOVE_DUPLICATES bad)
  list(JOIN bad "\n  " bad)
  message(FATAL_ERROR "undefined in the kernel archive:\n  ${bad}")
endif()
message(STATUS "no undefined symbols beyond kstd's")
