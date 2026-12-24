# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# kaos_add_qemu_test(<file.qtest> KERNEL_DIR <dir> [BOOTFS_DIR <dir>]) (LLD-12.6 §4.9): one CTest
# test per configuration the .qtest names (qemu.<name>.<config>), and one per control
# (qemu.<name>.<config>.control.<id>), which passes only when tools/qemu-run reports FAIL (a
# runner error, exit 2, fails it too). TIMEOUT is the .qtest's timeout + 30 s. The runner's
# files land in <build>/qemu-runs/<test>. KAOS_QEMU_CONFIGS (a list) restricts configurations.
# Each test takes harts / 2 (at least 1) `qemu_slots` of the superbuild's resource spec (§7):
# TCG gives every hart a host thread. A .qtest's boot images (its own and its controls') are made
# from their manifests into BOOTFS_DIR by the host's mkimage (§4.5), each once.
#
# A .qtest with `boards` also makes board.<name>.<board> and its controls, label board, if the list
# KAOS_BOARDS names that board (LLD-12.4 §4.9); exit 3 (taken, or needs a hand) is "skipped".
include_guard(GLOBAL)
find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
get_filename_component(KAOS_QEMU_SRC_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

# <build>/<name>: the table of these drivers (LLD-05.3 §4.3), for the images' manifests.
function(kaos_driver_table name)
  set(table ${CMAKE_BINARY_DIR}/${name})
  set(mkimage ${KAOS_BUILD_ROOT}/host/mkimage)
  add_custom_command(OUTPUT ${table} COMMAND ${mkimage} drivers --out ${table} ${ARGN}
    DEPENDS ${ARGN} ${mkimage} COMMENT "Building ${table}" VERBATIM)
  add_custom_target(${name} ALL DEPENDS ${table})
  set_property(GLOBAL APPEND PROPERTY KAOS_DRIVER_TABLES ${table})
endfunction()

function(kaos_bootfs_image manifest dir)
  get_filename_component(stem ${manifest} NAME_WE)
  if(TARGET bootfs-${stem})
    return()
  endif()
  set(img ${dir}/bootfs-${stem}.img)
  set(mkimage ${KAOS_BUILD_ROOT}/host/mkimage)
  get_property(tables GLOBAL PROPERTY KAOS_DRIVER_TABLES) # any image may have one
  add_custom_command(OUTPUT ${img}
    COMMAND ${mkimage} bootfs --manifest ${manifest} --root ${KAOS_BUILD_ROOT}/user-p1 --out ${img}
            --depfile ${img}.d
    DEPENDS ${manifest} ${mkimage} ${tables} DEPFILE ${img}.d
    COMMENT "Building ${img}" VERBATIM)
  add_custom_target(bootfs-${stem} ALL DEPENDS ${img})
endfunction()

function(kaos_add_qemu_test qtest)
  cmake_parse_arguments(Q "" "KERNEL_DIR;BOOTFS_DIR" "" ${ARGN})
  set(bootfs_args "")
  set(card_args "")
  set(runner ${KAOS_QEMU_SRC_ROOT}/tools/qemu-run)
  get_filename_component(qtest "${qtest}" ABSOLUTE)
  get_filename_component(name "${qtest}" NAME_WE)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${qtest} ${KAOS_QEMU_SRC_ROOT}/tools/qemu-configs.toml ${runner} ${KAOS_QEMU_SRC_ROOT}/tools/kaos_card.py
    ${KAOS_QEMU_SRC_ROOT}/tools/kaos_console.py)
  execute_process(COMMAND ${Python3_EXECUTABLE} ${runner} --describe ${qtest}
    OUTPUT_VARIABLE out ERROR_VARIABLE err RESULT_VARIABLE rc)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "${qtest}: ${err}")
  endif()
  string(REPLACE "\n" ";" lines "${out}")
  set(configs "")
  set(controls "")
  set(boards "")
  set(timeout 60)
  foreach(line IN LISTS lines)
    string(REPLACE " " ";" w "${line}")
    list(LENGTH w n)
    if(n LESS 2)
      continue()
    endif()
    list(GET w 0 kind)
    list(GET w 1 value)
    if(kind STREQUAL "config")
      list(GET w 2 label)
      list(GET w 3 harts)
      if(NOT KAOS_QEMU_CONFIGS OR value IN_LIST KAOS_QEMU_CONFIGS)
        list(APPEND configs "${value}:${label}:${harts}")
      endif()
    elseif(kind STREQUAL "board")
      if(value IN_LIST KAOS_BOARDS)
        list(APPEND boards ${value})
      endif()
    elseif(kind STREQUAL "control")
      list(APPEND controls ${value})
    elseif(kind STREQUAL "timeout")
      set(timeout ${value})
    elseif(kind STREQUAL "uboot") # from a card (LLD-12.3 §8.1); U-Boot itself is tools/get-uboot's
      set(card_args --mkimage ${KAOS_BUILD_ROOT}/host/mkimage)
    elseif(kind STREQUAL "disk-image") # a target of that name makes it in BOOTFS_DIR
      set(bootfs_args --bootfs-dir ${Q_BOOTFS_DIR})
    elseif(kind STREQUAL "bootfs")
      kaos_bootfs_image(${KAOS_QEMU_SRC_ROOT}/${value} ${Q_BOOTFS_DIR})
      set(bootfs_args --bootfs-dir ${Q_BOOTFS_DIR})
    endif()
  endforeach()
  math(EXPR ctest_timeout "${timeout} + 30")
  foreach(entry IN LISTS configs)
    string(REPLACE ":" ";" e "${entry}")
    list(GET e 0 config)
    list(GET e 1 label)
    list(GET e 2 harts)
    math(EXPR slots "${harts} / 2")
    if(slots LESS 1)
      set(slots 1)
    endif()
    set(test qemu.${name}.${config})
    add_test(NAME ${test}
      COMMAND ${Python3_EXECUTABLE} ${runner} --config ${config} --kernel-dir ${Q_KERNEL_DIR}
              --qtest ${qtest} ${bootfs_args} ${card_args} --workdir ${CMAKE_BINARY_DIR}/qemu-runs/${test})
    set_tests_properties(${test} PROPERTIES LABELS ${label} TIMEOUT ${ctest_timeout}
      RESOURCE_GROUPS "qemu_slots:${slots}")
    foreach(id IN LISTS controls)
      add_test(NAME ${test}.control.${id}
        COMMAND ${Python3_EXECUTABLE} ${runner} --config ${config} --kernel-dir ${Q_KERNEL_DIR}
                --qtest ${qtest} ${bootfs_args} ${card_args} --control ${id}
                --workdir ${CMAKE_BINARY_DIR}/qemu-runs/${test}.control.${id})
      set_tests_properties(${test}.control.${id} PROPERTIES LABELS qemu-control TIMEOUT ${ctest_timeout}
        PASS_REGULAR_EXPRESSION "^FAIL " RESOURCE_GROUPS "qemu_slots:${slots}")
    endforeach()
  endforeach()
  # The board's return, the loading and the reset after it take their time as well (LLD-12.4 §2).
  math(EXPR board_timeout "${timeout} + 1200")
  foreach(board IN LISTS boards)
    set(test board.${name}.${board})
    set(run ${Python3_EXECUTABLE} ${KAOS_QEMU_SRC_ROOT}/tools/board-run ${board} --kernel-dir ${Q_KERNEL_DIR}
        --qtest ${qtest} ${bootfs_args} --mkimage ${KAOS_BUILD_ROOT}/host/mkimage)
    add_test(NAME ${test} COMMAND ${run} --workdir ${CMAKE_BINARY_DIR}/board-runs/${name}.${board})
    set_tests_properties(${test} PROPERTIES LABELS board TIMEOUT ${board_timeout} SKIP_RETURN_CODE 3
      RESOURCE_LOCK board-${board})
    foreach(id IN LISTS controls)
      add_test(NAME ${test}.control.${id}
        COMMAND ${run} --control ${id} --workdir ${CMAKE_BINARY_DIR}/board-runs/${name}.control.${id}.${board})
      set_tests_properties(${test}.control.${id} PROPERTIES LABELS board TIMEOUT ${board_timeout}
        SKIP_RETURN_CODE 3 PASS_REGULAR_EXPRESSION "(^|\n)FAIL " RESOURCE_LOCK board-${board})
    endforeach()
  endforeach()
endfunction()
