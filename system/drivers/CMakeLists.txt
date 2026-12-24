# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The drivers of the boot image. Their manifests make system/boot/drivers (LLD-05.3 §4), in the
# images sub-build.
include(${CMAKE_CURRENT_LIST_DIR}/driver.cmake)
set(CMAKE_SKIP_RPATH ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/files)
kaos_driver(goldfish_rtc goldfish_rtc/goldfish_rtc.cpp)
kaos_driver(virtio_rng virtio_rng/virtio_rng.cpp)
kaos_driver(uart16550 uart16550/uart16550.cpp)

# The controls of the QEMU tests `clock`, `random` and `handover`.
kaos_driver(goldfish_rtc-high-first goldfish_rtc/goldfish_rtc.cpp)
target_compile_definitions(goldfish_rtc-high-first PRIVATE KAOS_RTC_FLAW_HIGH_FIRST)
kaos_driver(virtio_rng-twice virtio_rng/virtio_rng.cpp)
target_compile_definitions(virtio_rng-twice PRIVATE KAOS_RNG_FLAW_TWICE)
kaos_driver(uart16550-from-start uart16550/uart16550.cpp)
target_compile_definitions(uart16550-from-start PRIVATE KAOS_UART_FLAW_FROM_START)
