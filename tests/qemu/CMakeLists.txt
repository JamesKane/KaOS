# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The QEMU tests (LLD-12.6 §3.5, §4.9), registered from the images sub-build, which runs after
# the kernel and user sub-builds.
include(${KAOS_SRC}/cmake/KaosQemu.cmake)
set(kernels ${KAOS_BUILD_ROOT}/kernel-rv64/kernel)
kaos_driver_table(drivers-test ${CMAKE_CURRENT_SOURCE_DIR}/drivers/disk/manifest
  ${CMAKE_CURRENT_SOURCE_DIR}/drivers/random/manifest)
include(${KAOS_SRC}/system/drivers/product.cmake)
kaos_driver_table(drivers ${KAOS_PRODUCT_MANIFESTS}) # the product's

kaos_add_qemu_test(${CMAKE_CURRENT_SOURCE_DIR}/selftests.qtest KERNEL_DIR ${kernels})
kaos_add_qemu_test(${CMAKE_CURRENT_SOURCE_DIR}/console.qtest KERNEL_DIR ${kernels})
foreach(t IN ITEMS boot-qemu-1 release memory-sv48 trap-vec256 trap-vec1024 kstack selftest frames timer timer-sbi
        boot-qemu-smp smp-absent smp-class-vlenb smp-class-asid boot-qemu-stack-guard
        objects arena-profile ipi-all-pairs ipi-aia ipi-stop boot-qemu-lottery shootdown sched calls vm bootfs init spawn tlbstress ipc pager storm waits addr ring panic-reset stuck lease trips trips-one deaths hello dlopen ifunc ifunc-scalar libroot bemessage abicast loopers loopers-fair teams messages kernelkit tree debug budgets traps virtio virtio-messages virtio-noncoherent litmus demo statuses release-boot ended crash crash-threads services safe launch-fail clock random disk disk-dies net system handover echo devices-io devices-proof devices-dies
        bootfs-unaligned bootfs-digest probe-nocbom probe-nocboz probe-nopbmt probe-none entropy-zkr
        card card-memory-two card-memory-none card-registers vfs vfs-nodisk)
  kaos_add_qemu_test(${CMAKE_CURRENT_SOURCE_DIR}/${t}.qtest KERNEL_DIR ${kernels}
    BOOTFS_DIR ${CMAKE_BINARY_DIR})
endforeach()

# LLD-12.4 §8: tools/board-run, with QEMU as the board.
foreach(control IN ITEMS "" no-if)
  set(test boardrun.virt)
  set(more "")
  if(control)
    set(test boardrun.virt.control.${control})
    set(more --control ${control})
  endif()
  add_test(NAME ${test}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/boards/boardrun_virt
            --mkimage ${KAOS_BUILD_ROOT}/host/mkimage --kernel-dir ${kernels} --bootfs-dir ${CMAKE_BINARY_DIR}
            --workdir ${CMAKE_BINARY_DIR}/qemu-runs/${test} ${more})
  set_tests_properties(${test} PROPERTIES LABELS qemu TIMEOUT 300 RESOURCE_GROUPS "qemu_slots:2")
endforeach()
# It is found by its own words: anything else that goes wrong there is no proof.
set_tests_properties(boardrun.virt.control.no-if PROPERTIES LABELS qemu-control
  PASS_REGULAR_EXPRESSION "spoilt: exit 0, want 2;[^\n]*said: Starting kernel")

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
