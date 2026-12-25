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

# The disks of kfs*.qtest: a volume that the host's mkfs.kfs makes, in a partition. The second
# says that it is the one with the system, and the third has 100,000 files.
foreach(d IN ITEMS "kfs-disk|" "kfs-root-disk|--system" "kfs-many-disk|--many")
  string(REPLACE "|" ";" d "${d}")
  list(GET d 0 name)
  list(GET d 1 flag)
  add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/${name}.img
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/disks/make-kfs-disk --mkfs ${KAOS_BUILD_ROOT}/host/mkfs.kfs
            --workdir ${CMAKE_BINARY_DIR}/${name} --out ${CMAKE_BINARY_DIR}/${name}.img ${flag}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/disks/make-kfs-disk ${KAOS_BUILD_ROOT}/host/mkfs.kfs
    COMMENT "Building ${name}.img" VERBATIM)
  add_custom_target(${name} ALL DEPENDS ${CMAKE_BINARY_DIR}/${name}.img)
endforeach()

kaos_add_qemu_test(${CMAKE_CURRENT_SOURCE_DIR}/selftests.qtest KERNEL_DIR ${kernels})
kaos_add_qemu_test(${CMAKE_CURRENT_SOURCE_DIR}/console.qtest KERNEL_DIR ${kernels})
foreach(t IN ITEMS boot-qemu-1 release memory-sv48 trap-vec256 trap-vec1024 kstack selftest frames timer timer-sbi
        boot-qemu-smp smp-absent smp-class-vlenb smp-class-asid boot-qemu-stack-guard
        objects arena-profile ipi-all-pairs ipi-aia ipi-stop boot-qemu-lottery shootdown sched calls vm bootfs init spawn tlbstress ipc pager storm waits addr ring panic-reset stuck lease trips trips-one deaths hello dlopen ifunc ifunc-scalar libroot bemessage abicast loopers loopers-fair teams messages kernelkit priorities tree debug budgets traps virtio virtio-messages virtio-noncoherent litmus demo statuses release-boot ended crash crash-threads services safe launch-fail clock random disk disk-dies net system handover echo devices-io devices-proof devices-dies
        bootfs-unaligned bootfs-digest probe-nocbom probe-nocboz probe-nopbmt probe-none entropy-zkr
        card card-memory-two card-memory-none card-registers vfs vfs-nodisk kfs kfs-root kfs-root-flag kfs-root-never kfs-power kfs-time storagekit files suite llvm-libc signals children pipes terminal)
  kaos_add_qemu_test(${CMAKE_CURRENT_SOURCE_DIR}/${t}.qtest KERNEL_DIR ${kernels}
    BOOTFS_DIR ${CMAKE_BINARY_DIR})
endforeach()

# After kfs.qtest: the server's stop left a whole volume, with what no sync had seen. After
# kfs-power.qtest (`crash.power`): the cut left a whole volume, with all that was called safe.
foreach(config IN ITEMS virt-plic-1 virt-aia-8)
  foreach(t IN ITEMS kfs kfs-power storagekit)
    if(TEST qemu.${t}.${config})
      set(run ${CMAKE_BINARY_DIR}/qemu-runs/qemu.${t}.${config})
      set(more "")
      if(t STREQUAL "kfs-power")
        set(more --console ${run}/console.log)
      elseif(t STREQUAL "storagekit")
        set(more --kit)
      endif()
      add_test(NAME qemu.${t}-disk.${config}
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/disks/check-kfs-disk
                --check ${KAOS_BUILD_ROOT}/host/kfs_check --disk ${run}/blk.img ${more})
      set_tests_properties(qemu.${t}.${config} PROPERTIES FIXTURES_SETUP ${t}-disk-${config})
      set_tests_properties(qemu.${t}-disk.${config} PROPERTIES LABELS qemu TIMEOUT 120
        FIXTURES_REQUIRED ${t}-disk-${config})
    endif()
  endforeach()
endforeach()

# `crash.power` as LLD-12.5 §4.6 has it, at night: 50 cuts at random moments.
add_test(NAME qemu.kfs-power-many
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/crash-power --runs 50 --config virt-aia-8
          --qemu-run ${KAOS_SRC}/tools/qemu-run --qtest ${CMAKE_CURRENT_SOURCE_DIR}/kfs-power.qtest
          --checker ${CMAKE_CURRENT_SOURCE_DIR}/disks/check-kfs-disk --check ${KAOS_BUILD_ROOT}/host/kfs_check
          --kernel-dir ${kernels} --bootfs-dir ${CMAKE_BINARY_DIR} --workdir ${CMAKE_BINARY_DIR}/qemu-runs/qemu.kfs-power-many)
set_tests_properties(qemu.kfs-power-many PROPERTIES LABELS qemu-long TIMEOUT 3600 RESOURCE_GROUPS "qemu_slots:8")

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
