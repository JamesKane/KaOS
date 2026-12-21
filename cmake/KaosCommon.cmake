# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# Helpers every KaOS build uses (LLD-12.6 §5):
#   kaos_check_versions()   the pins, at configure (§4.6 check-versions)
#   kaos_add_check(<name> COMMAND <cmd...> CONTROL <cmd...> [CONTROL_REASON <regex>])
#   kaos_source_date_epoch(<var>), kaos_version(<var>)   reproducibility (§4.12)
# kaos_regime() arrives with check-regimes (build-order B.checks).
include_guard(GLOBAL)

get_filename_component(KAOS_SRC_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)

# Configure fails on an unpinned tool unless KAOS_ALLOW_UNPINNED is set; then it warns, and
# KAOS_UNPINNED marks every version string (§6) so no result from it is taken as evidence.
function(kaos_check_versions)
  set(KAOS_ALLOW_UNPINNED "$ENV{KAOS_ALLOW_UNPINNED}" CACHE STRING "1: unpinned tools warn, not fail")
  execute_process(
    COMMAND ${CMAKE_COMMAND} -E env "KAOS_LLVM_ROOT=${KAOS_LLVM_ROOT}" "KAOS_LLVM_SRC=${KAOS_LLVM_SRC}"
            ${Python3_EXECUTABLE} ${KAOS_SRC_ROOT}/tools/check/check-versions
    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE out)
  if(rc EQUAL 0)
    set(KAOS_UNPINNED OFF CACHE INTERNAL "")
  elseif(KAOS_ALLOW_UNPINNED)
    message(WARNING "Unpinned tools (KAOS_ALLOW_UNPINNED): images are marked 'unpinned'\n${out}")
    set(KAOS_UNPINNED ON CACHE INTERNAL "")
  else()
    message(FATAL_ERROR "check-versions failed (tools/versions.txt, LLD-12.6 §2.1):\n${out}"
                        "Install the pinned tools, or set KAOS_ALLOW_UNPINNED=1 to build anyway.")
  endif()
endfunction()

# Registers <name> and <name>.control, both labelled `check`. The control runs against its
# fixture and must fail: with CONTROL_REASON it passes only if the output matches (the check
# failed for the right reason), else only if it exits non-zero.
function(kaos_add_check name)
  cmake_parse_arguments(C "" "CONTROL_REASON" "COMMAND;CONTROL" ${ARGN})
  add_test(NAME ${name} COMMAND ${C_COMMAND})
  set_tests_properties(${name} PROPERTIES LABELS check)
  add_test(NAME ${name}.control COMMAND ${C_CONTROL})
  if(C_CONTROL_REASON)
    set_tests_properties(${name}.control PROPERTIES LABELS check PASS_REGULAR_EXPRESSION "${C_CONTROL_REASON}")
  else()
    set_tests_properties(${name}.control PROPERTIES LABELS check WILL_FAIL TRUE)
  endif()
endfunction()

# SOURCE_DATE_EPOCH: the environment's, else the last commit's time.
function(kaos_source_date_epoch var)
  if(DEFINED ENV{SOURCE_DATE_EPOCH})
    set(${var} "$ENV{SOURCE_DATE_EPOCH}" PARENT_SCOPE)
    return()
  endif()
  execute_process(COMMAND git -C ${KAOS_SRC_ROOT} log -1 --format=%ct
    OUTPUT_VARIABLE t OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE rc)
  if(NOT rc EQUAL 0 OR t STREQUAL "")
    set(t 0)
  endif()
  set(${var} "${t}" PARENT_SCOPE)
endfunction()

# The version string: `git describe --always --dirty`, marked when the tools are unpinned.
function(kaos_version var)
  execute_process(COMMAND git -C ${KAOS_SRC_ROOT} describe --always --dirty
    OUTPUT_VARIABLE v OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE rc)
  if(NOT rc EQUAL 0 OR v STREQUAL "")
    set(v "unknown")
  endif()
  if(KAOS_UNPINNED)
    string(APPEND v "-unpinned")
  endif()
  set(${var} "${v}" PARENT_SCOPE)
endfunction()
