# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The QEMU tests (LLD-12.6 §3.5, §4.9), registered from the images sub-build, which runs after
# the kernel and user sub-builds.
include(${KAOS_SRC}/cmake/KaosQemu.cmake)
set(kernels ${KAOS_BUILD_ROOT}/kernel-rv64/kernel)
kaos_driver_table(drivers-test ${CMAKE_CURRENT_SOURCE_DIR}/drivers/disk/manifest
  ${CMAKE_CURRENT_SOURCE_DIR}/drivers/random/manifest)

kaos_add_qemu_test(${CMAKE_CURRENT_SOURCE_DIR}/selftests.qtest KERNEL_DIR ${kernels})
kaos_add_qemu_test(${CMAKE_CURRENT_SOURCE_DIR}/console.qtest KERNEL_DIR ${kernels})
foreach(t IN ITEMS boot-qemu-1 release memory-sv48 trap-vec256 trap-vec1024 kstack selftest frames timer timer-sbi
        boot-qemu-smp smp-absent smp-class-vlenb smp-class-asid boot-qemu-stack-guard
        objects arena-profile ipi-all-pairs ipi-aia ipi-stop boot-qemu-lottery shootdown sched calls vm bootfs init spawn tlbstress ipc pager storm waits addr ring panic-reset stuck lease trips trips-one deaths hello dlopen ifunc ifunc-scalar libroot tree debug budgets traps virtio virtio-messages virtio-noncoherent litmus demo statuses release-boot ended crash crash-threads services safe launch-fail devices-io devices-proof devices-dies
        bootfs-unaligned bootfs-digest probe-nocbom probe-nocboz probe-nopbmt probe-none entropy-zkr
        card card-memory-two card-memory-none card-registers)
  kaos_add_qemu_test(${CMAKE_CURRENT_SOURCE_DIR}/${t}.qtest KERNEL_DIR ${kernels}
    BOOTFS_DIR ${CMAKE_BINARY_DIR})
endforeach()

# §4.11: the debugger scripts, each with its debugger; the boot image is stuck.qtest's.
foreach(debugger IN ITEMS lldb gdb)
  find_program(KAOS_${debugger} ${debugger} PATHS ${KAOS_LLVM_ROOT}/bin NO_DEFAULT_PATH)
  find_program(KAOS_${debugger} ${debugger} PATHS /usr/bin)
  if(KAOS_${debugger})
    add_test(NAME qemu.debugger.${debugger}
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/debuggers ${debugger} ${KAOS_${debugger}}
              ${kernels} ${CMAKE_BINARY_DIR}/bootfs-stuck.img)
    set_tests_properties(qemu.debugger.${debugger} PROPERTIES LABELS qemu TIMEOUT 120
      RESOURCE_GROUPS "qemu_slots:2")
  endif()
endforeach()
