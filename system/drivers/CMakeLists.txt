# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The drivers of the boot image. Their manifests make system/boot/drivers (LLD-05.3 §4), in the
# images sub-build.
include(${CMAKE_CURRENT_LIST_DIR}/driver.cmake)
set(CMAKE_SKIP_RPATH ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/files)
kaos_driver(goldfish_rtc goldfish_rtc/goldfish_rtc.cpp)

# The control of the QEMU test `clock`.
kaos_driver(goldfish_rtc-high-first goldfish_rtc/goldfish_rtc.cpp)
target_compile_definitions(goldfish_rtc-high-first PRIVATE KAOS_RTC_FLAW_HIGH_FIRST)
