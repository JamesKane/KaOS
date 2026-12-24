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
set(block virtio_block/virtio_block.cpp ${L}/driver/src/block_server.cpp ${L}/driver/src/block_core.cpp)
kaos_driver(virtio_block ${block})
set(net virtio_net/virtio_net.cpp ${L}/driver/src/network_server.cpp ${L}/driver/src/line_thread.cpp)
kaos_driver(virtio_net ${net})

# `disk-dies`: its first two starts end in the middle of their work.
kaos_driver(virtio_block-dies ${block} ${KAOS_SRC}/tests/h3/programs/dies.cpp)
target_compile_definitions(virtio_block-dies PRIVATE KAOS_KCALL_HOOK KAOS_DIES=2 KAOS_DIES_CALLS=150 KAOS_DIES_LATE_S=0)

# The controls of the QEMU tests `clock`, `random`, `handover`, `disk` and `net`.
kaos_driver(goldfish_rtc-high-first goldfish_rtc/goldfish_rtc.cpp)
target_compile_definitions(goldfish_rtc-high-first PRIVATE KAOS_RTC_FLAW_HIGH_FIRST)
kaos_driver(virtio_rng-twice virtio_rng/virtio_rng.cpp)
target_compile_definitions(virtio_rng-twice PRIVATE KAOS_RNG_FLAW_TWICE)
kaos_driver(uart16550-from-start uart16550/uart16550.cpp)
target_compile_definitions(uart16550-from-start PRIVATE KAOS_UART_FLAW_FROM_START)
kaos_driver(virtio_block-range ${block})
target_compile_definitions(virtio_block-range PRIVATE KAOS_BLOCK_FLAW_RANGE)
kaos_driver(virtio_net-length ${net})
target_compile_definitions(virtio_net-length PRIVATE KAOS_NET_FLAW_LENGTH)
