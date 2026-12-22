# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# kaos_add_model(<exe> SOURCES ... [LIBS ...] [FLAWS case...] [SMOKE_BOUND [k] [case=k ...]]
#                [TIMEOUT [s] [case=s ...]] [FULL_ONLY case...] [LITMUS])  (LLD-02.8 §5.4)
#
# Builds one executable and registers its cases, read from the source's case table (lines of
# the form `    {"<name>", E::<expect>`), so the table is the one list:
#   - a pass or gap case <c>: <c> (model-full, the whole search) and <c>.smoke (model-short,
#     run with --bound k, a preemption bound of SMOKE_BOUND, default 2, or the case's own
#     `case=k` where one case's smoke run would be too slow at the default);
#   - a flaw case <c>: <c> (model-short, unbounded: flaws are found in few executions); it
#     passes only if the checker fails for the case's reason (tests/model/harness.hpp).
# FULL_ONLY names cases too big for model-short: a pass case gets no .smoke, a flaw case is
# labelled model-full. FLAWS must name exactly the table's flaw cases, so a flaw the table
# parse missed is a configure error. TIMEOUT gives the model-full tests their CTest TIMEOUT:
# a bare number for every one, `case=s` for one (3x its last recorded time, §8.4), scaled by
# KAOS_MODEL_TIMEOUT_SCALE. <exe>.cases checks the parse against `<exe> --list`. LITMUS marks
# the checker's own controls: all model-short, no .smoke, and every other model test requires
# them to pass first (a fixture).
#
# Memory. A checker run's state space can grow to many GB, and several in parallel once took
# the whole desktop down through the kernel OOM killer. So:
#   - every model test runs under a memory cap: a transient systemd user scope (MemoryMax,
#     no swap) when one is available, else `prlimit --as` (unsanitized builds only: ASan
#     reserves terabytes of address space). A test over its cap is killed and fails alone;
#   - model-full tests hold the RESOURCE_LOCK kaos_model_full, so no two run at once
#     whatever -j says, and the default test presets leave them out (see CMakePresets.json).
set(KAOS_MODEL_MEMORY_MAX "4G" CACHE STRING
  "Memory cap for one model-short test (systemd size: 512M, 4G, ...; empty for none)")
set(KAOS_MODEL_FULL_MEMORY_MAX "16G" CACHE STRING
  "Memory cap for one model-full test (systemd size; empty for none)")

if(KAOS_HOST_SANITIZE)
  set(scale_default 30)  # ASan's S2 full set: about 4 minutes against 7 s plain
else()
  set(scale_default 1)
endif()
set(KAOS_MODEL_TIMEOUT_SCALE ${scale_default} CACHE STRING
  "Multiplier for model tests' TIMEOUTs (sanitized builds run tens of times slower)")
set(KAOS_MODEL_SHORT_TIMEOUT 300 CACHE STRING
  "CTest TIMEOUT in seconds of one model-short test, before the scale (§8.4's 5-minute tier)")

# How a capped test is launched: "systemd", "prlimit" or "" (none). Probed once per build tree.
if(NOT DEFINED KAOS_MODEL_CAP_METHOD)
  set(method "")
  find_program(KAOS_SYSTEMD_RUN systemd-run)
  find_program(KAOS_PRLIMIT prlimit)
  if(KAOS_SYSTEMD_RUN)
    execute_process(
      COMMAND ${KAOS_SYSTEMD_RUN} --user --scope --quiet --collect -p MemoryMax=64M true
      RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
    if(rc EQUAL 0)
      set(method systemd)
    endif()
  endif()
  if(NOT method AND KAOS_PRLIMIT AND NOT KAOS_HOST_SANITIZE)
    set(method prlimit)
  endif()
  if(NOT method)
    message(WARNING "Model tests will run WITHOUT a memory cap: no usable systemd user "
                    "session, and prlimit is unusable or the build is sanitized.")
  endif()
  set(KAOS_MODEL_CAP_METHOD "${method}" CACHE INTERNAL "")
endif()

# Sets <out> to the launcher prefix for a test capped at <size> (systemd syntax).
function(kaos_model_launcher out size)
  set(cmd "")
  if(size STREQUAL "")
  elseif(KAOS_MODEL_CAP_METHOD STREQUAL "systemd")
    set(cmd ${KAOS_SYSTEMD_RUN} --user --scope --quiet --collect
            -p MemoryMax=${size} -p MemorySwapMax=0 --)
  elseif(KAOS_MODEL_CAP_METHOD STREQUAL "prlimit")
    if(NOT size MATCHES "^([0-9]+)([KMGT]?)$")
      message(FATAL_ERROR "Memory cap '${size}' is not <number>[K|M|G|T]")
    endif()
    set(bytes ${CMAKE_MATCH_1})
    set(units _ K M G T)
    list(FIND units "${CMAKE_MATCH_2}" power)  # K -> 1, M -> 2, G -> 3, T -> 4, none -> -1
    while(power GREATER 0)
      math(EXPR bytes "${bytes} * 1024")
      math(EXPR power "${power} - 1")
    endwhile()
    set(cmd ${KAOS_PRLIMIT} --as=${bytes} --)
  endif()
  set(${out} ${cmd} PARENT_SCOPE)
endfunction()

function(kaos_add_model exe)
  cmake_parse_arguments(M "LITMUS" "" "SOURCES;LIBS;FLAWS;TIMEOUT;FULL_ONLY;SMOKE_BOUND" ${ARGN})
  set(smoke_bound 2)
  set(smoke_cases "")
  foreach(b IN LISTS M_SMOKE_BOUND)
    if(b MATCHES "^([A-Za-z0-9_.-]+)=([0-9]+)$")
      set(smoke_${CMAKE_MATCH_1} ${CMAKE_MATCH_2})
      list(APPEND smoke_cases ${CMAKE_MATCH_1})
    elseif(b MATCHES "^[0-9]+$")
      set(smoke_bound ${b})
    else()
      message(FATAL_ERROR "kaos_add_model(${exe}): SMOKE_BOUND wants <k> or <case>=<k>, not ${b}")
    endif()
  endforeach()
  add_executable(${exe} ${M_SOURCES})
  target_link_libraries(${exe} PRIVATE kaos_check ${M_LIBS})
  target_include_directories(${exe} PRIVATE ${KAOS_SRC}/tests/model)

  set(cases "")
  set(listing "")
  foreach(src IN LISTS M_SOURCES)
    file(STRINGS ${src} lines REGEX "^    {\"[A-Za-z0-9_.-]+\", E::[a-z]+")
    foreach(line IN LISTS lines)
      string(REGEX REPLACE "^    {\"([A-Za-z0-9_.-]+)\", E::([a-z]+).*" "\\1;\\2" pair "${line}")
      list(GET pair 0 name)
      list(GET pair 1 expect)
      list(APPEND cases ${name})
      set(expect_${name} ${expect})
      string(APPEND listing "${name} ${expect}\n")
    endforeach()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${src})
  endforeach()

  # FLAWS: the flaw cases, exactly.
  if(NOT M_LITMUS)
    set(table_flaws "")
    foreach(c IN LISTS cases)
      if(expect_${c} STREQUAL "flaw")
        list(APPEND table_flaws ${c})
      endif()
    endforeach()
    set(want ${M_FLAWS})
    list(SORT want)
    list(SORT table_flaws)
    if(NOT want STREQUAL table_flaws)
      message(FATAL_ERROR "kaos_add_model(${exe}): FLAWS is\n  ${want}\nbut the case table's "
                          "flaw cases are\n  ${table_flaws}")
    endif()
  endif()
  foreach(c IN LISTS smoke_cases)
    if(NOT c IN_LIST cases)
      message(FATAL_ERROR "kaos_add_model(${exe}): SMOKE_BOUND names ${c}, not in the case table")
    endif()
  endforeach()
  foreach(c IN LISTS M_FULL_ONLY)
    if(NOT c IN_LIST cases)
      message(FATAL_ERROR "kaos_add_model(${exe}): FULL_ONLY names ${c}, not in the case table")
    endif()
  endforeach()

  # TIMEOUT: a default and per-case values for the model-full tests.
  set(full_timeout "")
  foreach(t IN LISTS M_TIMEOUT)
    if(t MATCHES "^([A-Za-z0-9_.-]+)=([0-9]+)$")
      if(NOT CMAKE_MATCH_1 IN_LIST cases)
        message(FATAL_ERROR "kaos_add_model(${exe}): TIMEOUT names ${CMAKE_MATCH_1}, not a case")
      endif()
      set(timeout_${CMAKE_MATCH_1} ${CMAKE_MATCH_2})
    elseif(t MATCHES "^[0-9]+$")
      set(full_timeout ${t})
    else()
      message(FATAL_ERROR "kaos_add_model(${exe}): TIMEOUT wants <s> or <case>=<s>, not ${t}")
    endif()
  endforeach()
  math(EXPR short_timeout "${KAOS_MODEL_SHORT_TIMEOUT} * ${KAOS_MODEL_TIMEOUT_SCALE}")

  kaos_model_launcher(short_launch "${KAOS_MODEL_MEMORY_MAX}")
  kaos_model_launcher(full_launch "${KAOS_MODEL_FULL_MEMORY_MAX}")
  set(short_tests "")
  set(full_tests "")
  foreach(c IN LISTS cases)
    if(M_LITMUS)
      add_test(NAME ${c} COMMAND ${short_launch} $<TARGET_FILE:${exe}> ${c})
      list(APPEND short_tests ${c})
    elseif(expect_${c} STREQUAL "flaw")
      if(c IN_LIST M_FULL_ONLY)
        add_test(NAME ${c} COMMAND ${full_launch} $<TARGET_FILE:${exe}> ${c})
        list(APPEND full_tests ${c})
      else()
        add_test(NAME ${c} COMMAND ${short_launch} $<TARGET_FILE:${exe}> ${c})
        list(APPEND short_tests ${c})
      endif()
    else()
      add_test(NAME ${c} COMMAND ${full_launch} $<TARGET_FILE:${exe}> ${c})
      list(APPEND full_tests ${c})
      if(NOT c IN_LIST M_FULL_ONLY)
        set(k ${smoke_bound})
        if(DEFINED smoke_${c})
          set(k ${smoke_${c}})
        endif()
        add_test(NAME ${c}.smoke COMMAND ${short_launch} $<TARGET_FILE:${exe}> --bound ${k} ${c})
        list(APPEND short_tests ${c}.smoke)
      endif()
    endif()
  endforeach()
  foreach(t IN LISTS short_tests)
    set_tests_properties(${t} PROPERTIES LABELS model-short TIMEOUT ${short_timeout})
  endforeach()
  foreach(t IN LISTS full_tests)
    set_tests_properties(${t} PROPERTIES LABELS model-full RESOURCE_LOCK kaos_model_full)
    if(DEFINED timeout_${t})
      math(EXPR s "${timeout_${t}} * ${KAOS_MODEL_TIMEOUT_SCALE}")
    elseif(NOT full_timeout STREQUAL "")
      math(EXPR s "${full_timeout} * ${KAOS_MODEL_TIMEOUT_SCALE}")
    else()
      set(s "")
    endif()
    if(NOT s STREQUAL "")
      set_tests_properties(${t} PROPERTIES TIMEOUT ${s})
    endif()
  endforeach()
  foreach(t IN LISTS short_tests full_tests)
    if(M_LITMUS)
      set_tests_properties(${t} PROPERTIES FIXTURES_SETUP checker_litmus)
    else()
      set_tests_properties(${t} PROPERTIES FIXTURES_REQUIRED checker_litmus)
    endif()
  endforeach()

  # <exe>.cases: the table as CMake parsed it equals what the executable lists.
  file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/${exe}.cases "${listing}")
  add_test(NAME ${exe}.cases
    COMMAND ${CMAKE_COMMAND} -DEXE=$<TARGET_FILE:${exe}>
            -DEXPECTED=${CMAKE_CURRENT_BINARY_DIR}/${exe}.cases
            -P ${KAOS_SRC}/cmake/model_cases.cmake)
  set_tests_properties(${exe}.cases PROPERTIES LABELS model-short)
endfunction()
