# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# CMake's description of KaOS as a target (LLD-10.5 §4.2). UNIX here means "Unix paths and tools" to
# CMake and LLVM's build files; the compiler does not define __unix__.
set(UNIX 1)
set(KAOS 1)
set(CMAKE_DL_LIBS "dl")

set(CMAKE_SHARED_LIBRARY_PREFIX "lib")
set(CMAKE_SHARED_LIBRARY_SUFFIX ".so")
set(CMAKE_SHARED_MODULE_PREFIX "")
set(CMAKE_SHARED_MODULE_SUFFIX ".so")
set(CMAKE_FIND_LIBRARY_PREFIXES "lib")
set(CMAKE_FIND_LIBRARY_SUFFIXES ".so" ".a")
set(CMAKE_PLATFORM_USES_PATH_WHEN_NO_SONAME 0)

foreach(lang C CXX ASM)
  set(CMAKE_${lang}_COMPILE_OPTIONS_PIC "-fPIC")
  set(CMAKE_${lang}_COMPILE_OPTIONS_PIE "-fPIE")
  set(CMAKE_SHARED_LIBRARY_${lang}_FLAGS "-fPIC")
  set(CMAKE_SHARED_LIBRARY_CREATE_${lang}_FLAGS "-shared")
  set(CMAKE_SHARED_MODULE_CREATE_${lang}_FLAGS "-shared")
  set(CMAKE_SHARED_LIBRARY_SONAME_${lang}_FLAG "-Wl,-soname,")
  set(CMAKE_SHARED_LIBRARY_LINK_${lang}_FLAGS "")
  # No image has a run path (LLD-10.5 §4.5): library directories come from the namespace.
  set(CMAKE_SHARED_LIBRARY_RUNTIME_${lang}_FLAG "")
endforeach()
set(CMAKE_SKIP_RPATH ON)
