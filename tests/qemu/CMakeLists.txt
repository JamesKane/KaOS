# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The QEMU tests (LLD-12.6 §3.5, §4.9), registered from the images sub-build, which runs after
# the kernel and user sub-builds.
include(${KAOS_SRC}/cmake/KaosQemu.cmake)
set(kernels ${KAOS_BUILD_ROOT}/kernel-rv64/kernel)

kaos_add_qemu_test(${CMAKE_CURRENT_SOURCE_DIR}/selftests.qtest KERNEL_DIR ${kernels})
kaos_add_qemu_test(${CMAKE_CURRENT_SOURCE_DIR}/console.qtest KERNEL_DIR ${kernels})
foreach(t IN ITEMS boot-qemu-1 release memory-sv48 trap-vec256 trap-vec1024 kstack selftest frames timer timer-sbi
        boot-qemu-smp smp-absent smp-class-vlenb smp-class-asid boot-qemu-stack-guard
        objects arena-profile ipi-all-pairs ipi-aia ipi-stop boot-qemu-lottery shootdown sched calls vm bootfs init spawn tlbstress ipc pager storm waits addr ring panic-reset stuck lease trips trips-one deaths tree
        bootfs-unaligned bootfs-digest probe-nocbom probe-nocboz probe-nopbmt probe-none entropy-zkr)
  kaos_add_qemu_test(${CMAKE_CURRENT_SOURCE_DIR}/${t}.qtest KERNEL_DIR ${kernels}
    BOOTFS_DIR ${CMAKE_BINARY_DIR})
endforeach()
