# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# kaos_add_qemu_test(<file.qtest> KERNEL_DIR <dir> [BOOTFS_DIR <dir>]) (LLD-12.6 §4.9): one CTest
# test per configuration the .qtest names (qemu.<name>.<config>), and one per control
# (qemu.<name>.<config>.control.<id>), which passes only when tools/qemu-run reports FAIL (a
# runner error, exit 2, fails it too). TIMEOUT is the .qtest's timeout + 30 s. The runner's
# files land in <build>/qemu-runs/<test>. KAOS_QEMU_CONFIGS (a list) restricts configurations.
# Each test takes harts / 2 (at least 1) `qemu_slots` of the superbuild's resource spec (§7):
# TCG gives every hart a host thread.
include_guard(GLOBAL)
find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
get_filename_component(KAOS_QEMU_SRC_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

function(kaos_add_qemu_test qtest)
  cmake_parse_arguments(Q "" "KERNEL_DIR" "" ${ARGN})
  set(runner ${KAOS_QEMU_SRC_ROOT}/tools/qemu-run)
  get_filename_component(qtest "${qtest}" ABSOLUTE)
  get_filename_component(name "${qtest}" NAME_WE)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${qtest} ${KAOS_QEMU_SRC_ROOT}/tools/qemu-configs.toml ${runner})
  execute_process(COMMAND ${Python3_EXECUTABLE} ${runner} --describe ${qtest}
    OUTPUT_VARIABLE out ERROR_VARIABLE err RESULT_VARIABLE rc)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "${qtest}: ${err}")
  endif()
  string(REPLACE "\n" ";" lines "${out}")
  set(configs "")
  set(controls "")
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
    elseif(kind STREQUAL "control")
      list(APPEND controls ${value})
    elseif(kind STREQUAL "timeout")
      set(timeout ${value})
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
              --qtest ${qtest} --workdir ${CMAKE_BINARY_DIR}/qemu-runs/${test})
    set_tests_properties(${test} PROPERTIES LABELS ${label} TIMEOUT ${ctest_timeout}
      RESOURCE_GROUPS "qemu_slots:${slots}")
    foreach(id IN LISTS controls)
      add_test(NAME ${test}.control.${id}
        COMMAND ${Python3_EXECUTABLE} ${runner} --config ${config} --kernel-dir ${Q_KERNEL_DIR}
                --qtest ${qtest} --control ${id} --workdir ${CMAKE_BINARY_DIR}/qemu-runs/${test}.control.${id})
      set_tests_properties(${test}.control.${id} PROPERTIES LABELS qemu-control TIMEOUT ${ctest_timeout}
        PASS_REGULAR_EXPRESSION "^FAIL " RESOURCE_GROUPS "qemu_slots:${slots}")
    endforeach()
  endforeach()
endfunction()
