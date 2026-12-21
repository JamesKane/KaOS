# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# kaos_add_model(<exe> SOURCES ... [LIBS ...] [FULL case...] [LITMUS])  (LLD-02.8 §5.4)
#
# Builds one executable and registers one CTest test per case. The case names are read from
# the source's case table (lines of the form `    {"<name>", E::...`), so the table is the one
# list. Cases named in FULL are labelled model-full; the rest model-short. LITMUS marks the
# checker's own controls: every other model test requires them to pass first (a fixture).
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
  cmake_parse_arguments(M "LITMUS" "" "SOURCES;LIBS;FULL" ${ARGN})
  add_executable(${exe} ${M_SOURCES})
  target_link_libraries(${exe} PRIVATE kaos_check ${M_LIBS})
  target_include_directories(${exe} PRIVATE ${PROJECT_SOURCE_DIR}/tests/model)
  set(cases "")
  foreach(src IN LISTS M_SOURCES)
    file(STRINGS ${src} lines REGEX "^    {\"[A-Za-z0-9_.-]+\", E::")
    foreach(line IN LISTS lines)
      string(REGEX REPLACE "^    {\"([A-Za-z0-9_.-]+)\".*" "\\1" name "${line}")
      list(APPEND cases ${name})
    endforeach()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${src})
  endforeach()
  kaos_model_launcher(short_launch "${KAOS_MODEL_MEMORY_MAX}")
  kaos_model_launcher(full_launch "${KAOS_MODEL_FULL_MEMORY_MAX}")
  foreach(c IN LISTS cases)
    if(c IN_LIST M_FULL)
      add_test(NAME ${c} COMMAND ${full_launch} $<TARGET_FILE:${exe}> ${c})
      set_tests_properties(${c} PROPERTIES LABELS model-full RESOURCE_LOCK kaos_model_full)
    else()
      add_test(NAME ${c} COMMAND ${short_launch} $<TARGET_FILE:${exe}> ${c})
      set_tests_properties(${c} PROPERTIES LABELS model-short)
    endif()
    if("address" IN_LIST KAOS_HOST_SANITIZE)
      # A run the checker drops mid-way strands its fiber's ASan fake stack: Fiber::start()
      # forgets it (lib/check/src/fiber.cpp), and ASan frees a fake stack only from the fiber
      # that owns it. Thousands of dropped runs took one case from 53 MB to 10 GB. Until the
      # checker unwinds dropped fibers, model tests go without stack-use-after-return checks.
      set_tests_properties(${c} PROPERTIES
        ENVIRONMENT "ASAN_OPTIONS=detect_stack_use_after_return=0")
    endif()
    if(M_LITMUS)
      set_tests_properties(${c} PROPERTIES FIXTURES_SETUP checker_litmus)
    else()
      set_tests_properties(${c} PROPERTIES FIXTURES_REQUIRED checker_litmus)
    endif()
  endforeach()
endfunction()
