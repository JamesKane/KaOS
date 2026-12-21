# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# Determinism (LLD-02.8 §8.3): two runs of one model case give identical results, states,
# executions and finals. Only the wall time may differ.
#   cmake [-DLAUNCH=<launcher;...>] -DEXE=<model exe> -DCASE=<case> -P same_twice.cmake
foreach(run 1 2)
  execute_process(COMMAND ${LAUNCH} ${EXE} ${CASE}
    OUTPUT_VARIABLE out RESULT_VARIABLE rc ERROR_VARIABLE err)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "run ${run} of ${CASE} did not meet its expectation (${rc}):\n${out}${err}")
  endif()
  string(REGEX MATCH "MODEL [^\n]*" line "${out}")
  if(line STREQUAL "")
    message(FATAL_ERROR "run ${run} of ${CASE} printed no MODEL line:\n${out}")
  endif()
  string(REGEX REPLACE " seconds=[0-9.]+" "" line_${run} "${line}")
endforeach()
if(NOT line_1 STREQUAL line_2)
  message(FATAL_ERROR "${CASE} is not deterministic:\n  ${line_1}\n  ${line_2}")
endif()
message(STATUS "twice: ${line_1}")
