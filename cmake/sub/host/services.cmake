# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# P2.init's parts that need no kernel (LLD-03.2 §8, LLD-03.7 §8): tier H1.
set(ST ${S}/system/libs/servicetable)
add_library(kaos_servicetable STATIC ${ST}/src/servicetable.cpp)
target_include_directories(kaos_servicetable PUBLIC ${ST}/include ${S}/kernel/include)
target_link_libraries(mkimage PRIVATE kaos_servicetable)

set(service_tests ${S}/tests/host/services)
kaos_add_ktest(servicetable_test SOURCES ${service_tests}/servicetable_test.cpp LIBS kaos_servicetable LABELS h1)
kaos_add_ktest(supervisor_test SOURCES ${service_tests}/supervisor_test.cpp LIBS kaos_servicetable LABELS h1)
target_include_directories(supervisor_test PRIVATE ${S}/system/libs/service/include)

# kaos_h1_control(<test> <name> <define> <suite> <case> <regex> SOURCES <src...>): the test, built
# with the define, must fail and say so.
function(kaos_h1_control test name define suite case says)
  cmake_parse_arguments(C "" "" "SOURCES;INCLUDES;LIBS" ${ARGN})
  set(exe ${test}_flaw_${name})
  add_executable(${exe} ${C_SOURCES} $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(${exe} PRIVATE kaos_ktest kaos_abi ${C_LIBS})
  target_include_directories(${exe} PRIVATE ${C_INCLUDES})
  target_compile_definitions(${exe} PRIVATE ${define}=1)
  add_test(NAME ${test}.control-${name} COMMAND ${exe} --suite ${suite} --case ${case})
  set_tests_properties(${test}.control-${name} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${says}")
endfunction()
kaos_h1_control(servicetable_test cycle KAOS_SERVICETABLE_FLAW_CYCLE servicetable cycle "FAIL .*!t.read"
  SOURCES ${service_tests}/servicetable_test.cpp ${ST}/src/servicetable.cpp INCLUDES ${ST}/include)
set(sup SOURCES ${service_tests}/supervisor_test.cpp LIBS kaos_servicetable INCLUDES ${S}/system/libs/service/include)
kaos_h1_control(supervisor_test needs KAOS_INIT_FLAW_NEEDS init_order random_tables "FAIL .*history.size" ${sup})
kaos_h1_control(supervisor_test count KAOS_INIT_FLAW_COUNT_STAYS init_policy three_failures "FAIL .*Phase::Running" ${sup})
kaos_h1_control(supervisor_test stop KAOS_INIT_FLAW_STOP_ORDER init_order random_tables "FAIL .*wrong_stop" ${sup})

# A terminal's lines (LLD-10.4 §8).
kaos_h1_control(pty_test eof KAOS_PTY_FLAW_EOF_ALWAYS pty lines "FAIL .*<abc>"
  SOURCES ${S}/tests/host/pty/line_test.cpp ${S}/system/libs/pty/src/line.cpp INCLUDES ${S}/system/libs/pty/include)

# libroot's descriptors (LLD-10.1 §8) and signals (LLD-10.2 §8).
kaos_h1_control(fd_test lowest-stays KAOS_ROOT_FLAW_LOWEST_STAYS fd table "FAIL .*got == want"
  SOURCES ${S}/tests/host/libroot/fd_test.cpp INCLUDES ${S}/system/runtime/libroot/os)
kaos_h1_control(signal_test not-opened KAOS_ROOT_FLAW_NOT_OPENED signals pending "FAIL .*opened"
  SOURCES ${S}/tests/host/libroot/signal_test.cpp INCLUDES ${S}/system/runtime/libroot/os)
kaos_h1_control(child_test dup-same KAOS_ROOT_FLAW_DUP_SAME spawn actions "FAIL .*all_of.plan. == model"
  SOURCES ${S}/tests/host/libroot/child_test.cpp LIBS kaos_root_sync)

# The crash report's text.
set(CR ${S}/system/libs/crash)
set(crash_includes ${CR}/include ${S}/system/libs/service/include ${S}/system/runtime/startup/include
  ${S}/kernel/include)
add_library(kaos_crash STATIC ${CR}/src/crash.cpp)
target_include_directories(kaos_crash PUBLIC ${crash_includes})
kaos_add_ktest(crash_test SOURCES ${service_tests}/crash_test.cpp LIBS kaos_crash LABELS h1)
set(cr SOURCES ${service_tests}/crash_test.cpp ${CR}/src/crash.cpp INCLUDES ${crash_includes})
kaos_h1_control(crash_test growth KAOS_CRASH_FLAW_NO_GROWTH crash_frames loop "FAIL .*lines" ${cr})
kaos_h1_control(crash_test escape KAOS_TEXT_FLAW_NOT_ESCAPED crash_report text "FAIL .*crash" ${cr})

# The system log's lines, and the domain factory.
set(service_includes ${S}/system/servers ${S}/system/libs/service/include ${S}/system/libs/logclient/include
  ${S}/system/runtime/startup/include ${S}/kernel/include)
foreach(t log factory)
  kaos_add_ktest(${t}_test SOURCES ${service_tests}/${t}_test.cpp LIBS kaos_abi LABELS h1)
  target_include_directories(${t}_test PRIVATE ${service_includes})
endforeach()
kaos_h1_control(log_test forge KAOS_TEXT_FLAW_NOT_ESCAPED log_lines forge "FAIL .*log_test"
  SOURCES ${service_tests}/log_test.cpp INCLUDES ${service_includes})
kaos_h1_control(factory_test victim KAOS_INIT_FLAW_VICTIM init_pressure victim "FAIL .*victim"
  SOURCES ${service_tests}/factory_test.cpp INCLUDES ${service_includes})

# mkimage refuses a service table that `init` would not take.
foreach(t ok key image)
  file(WRITE ${CMAKE_BINARY_DIR}/table/${t}.services
    "service a\n\timage system/a\n\tsignature application/x-vnd.a\n")
  file(WRITE ${CMAKE_BINARY_DIR}/table/${t}.manifest
    "file system/a ../stubs/service exec\nfile system/boot/services ${t}.services config\n")
  add_test(NAME mkimage.table-${t} COMMAND mkimage bootfs
    --manifest ${CMAKE_BINARY_DIR}/table/${t}.manifest --root ${CMAKE_BINARY_DIR}/table
    --out ${CMAKE_BINARY_DIR}/table/${t}.img)
  set_tests_properties(mkimage.table-${t} PROPERTIES LABELS h1)
endforeach()
file(APPEND ${CMAKE_BINARY_DIR}/table/key.services "\tcolour blue\n")
file(APPEND ${CMAKE_BINARY_DIR}/table/image.services
  "service b\n\timage system/b\n\tsignature application/x-vnd.b\n")
set_tests_properties(mkimage.table-key PROPERTIES PASS_REGULAR_EXPRESSION "line 4: an unknown key")
set_tests_properties(mkimage.table-image PROPERTIES
  PASS_REGULAR_EXPRESSION "line 4: system/b is not a program of the image")

# kaos_fuzz(<name> <flaw define> <what the control says> SOURCES INCLUDES [DEFINES] [SEEDS]): smoke and control in
# every run, `full` in the nightly one.
function(kaos_fuzz name flaw says)
  cmake_parse_arguments(F "" "" "SOURCES;INCLUDES;DEFINES;SEEDS" ${ARGN})
  foreach(variant ${name}_fuzz ${name}_fuzz_flaw)
    add_executable(${variant} ${F_SOURCES})
    target_include_directories(${variant} PRIVATE ${F_INCLUDES})
    target_compile_definitions(${variant} PRIVATE ${F_DEFINES})
    target_compile_options(${variant} PRIVATE ${fuzz_flags})
    target_link_options(${variant} PRIVATE ${fuzz_flags})
  endforeach()
  target_compile_definitions(${name}_fuzz_flaw PRIVATE ${flaw}=1)
  foreach(t smoke full control)
    set(corpus ${CMAKE_BINARY_DIR}/fuzz/${name}-${t})
    file(MAKE_DIRECTORY ${corpus})
    set(exe ${name}_fuzz)
    set(runs 200000)
    set(cap -max_total_time=5)
    if(t STREQUAL "full")
      set(runs 10000000)
      set(cap -max_total_time=120)
    elseif(t STREQUAL "control")
      set(exe ${name}_fuzz_flaw)
      set(runs 10000000)
      set(cap -max_total_time=60 -timeout=2)
    endif()
    add_test(NAME ${name}_fuzz.${t}
      COMMAND ${fuzz_launch} $<TARGET_FILE:${exe}> ${fuzz_args} ${cap} -runs=${runs} -seed=1
              -artifact_prefix=${corpus}/ ${corpus} ${S}/tests/data/fuzz/${name} ${F_SEEDS})
  endforeach()
  set_tests_properties(${name}_fuzz.smoke PROPERTIES LABELS "fuzz;h1")
  set_tests_properties(${name}_fuzz.full PROPERTIES LABELS "fuzz-full" RESOURCE_LOCK kaos_model_full)
  set_tests_properties(${name}_fuzz.control PROPERTIES LABELS "fuzz;h1" PASS_REGULAR_EXPRESSION "${says}")
endfunction()
if(NOT KAOS_HOST_SANITIZE MATCHES "thread")
  kaos_fuzz(servicetable KAOS_SERVICETABLE_FLAW_CYCLE "ERROR: libFuzzer: deadly signal"
    SOURCES ${service_tests}/servicetable_fuzz.cpp ${ST}/src/servicetable.cpp
    INCLUDES ${ST}/include ${S}/kernel/include)
  kaos_fuzz(crash KAOS_CRASH_FLAW_NO_LIMIT "ERROR: libFuzzer: timeout"
    SOURCES ${service_tests}/crash_fuzz.cpp ${CR}/src/crash.cpp INCLUDES ${crash_includes})
  # LLD-10.4 §8's pipe.hostile.
  kaos_fuzz(pipe KAOS_PIPE_FLAW_LENGTH "ERROR: AddressSanitizer|runtime error"
    SOURCES ${S}/tests/host/pipe/pipe_fuzz.cpp
    INCLUDES ${S}/lib/pipe/include ${S}/lib/sync/include ${S}/lib/sync/host/include)
endif()

# The loader without a kernel: images out of files, and the cache (LLD-03.3 §8).
set(LO ${S}/system/servers/loader)
set(loader_test SOURCES ${service_tests}/loader_test.cpp ${LO}/cache.cpp ${LO}/image.cpp
    ${S}/system/libs/imageload/src/reply.cpp
  LIBS kaos_bootfs kaos_elf
  INCLUDES ${S}/system/libs/imageload/include ${S}/system/runtime/startup/include ${S}/kernel/include)
kaos_add_ktest(loader_test SOURCES ${service_tests}/loader_test.cpp ${LO}/cache.cpp ${LO}/image.cpp
  ${S}/system/libs/imageload/src/reply.cpp LIBS kaos_bootfs kaos_elf LABELS h1)
target_include_directories(loader_test PRIVATE ${S}/system/libs/imageload/include
  ${S}/system/runtime/startup/include ${S}/kernel/include)
set(loader_tests loader_test)
foreach(c IN ITEMS "no-stat|NO_STAT|image|race|FAIL .*holds" "first-read|FIRST_READ|image|liar|FAIL .*read_headers"
    "no-keys|NO_KEYS|cache|share|FAIL .*images.. == 1" "whole-share|WHOLE_SHARE|cache|limit|FAIL .*c.use"
    "rsrc-apart|RSRC_APART|image|resources|the digest is of other resources"
    "evict-used|EVICT_USED|cache|evict|FAIL .*c.images")
  string(REPLACE "|" ";" c "${c}")
  list(GET c 0 name)
  list(GET c 1 define)
  list(GET c 2 suite)
  list(GET c 3 case)
  list(GET c 4 says)
  kaos_h1_control(loader_test ${name} KAOS_LOADER_FLAW_${define} loader_${suite} ${case} "${says}" ${loader_test})
  list(APPEND loader_tests loader_test_flaw_${name})
endforeach()
foreach(t IN LISTS loader_tests)
  target_compile_definitions(${t} PRIVATE KAOS_ELF_SAMPLE="${CMAKE_CURRENT_BINARY_DIR}/elf/libsample.so"
    KAOS_ELF_RSRC="${CMAKE_CURRENT_BINARY_DIR}/elf/librsrc.so"
    KAOS_ELF_RSRC_DATA="${S}/tests/data/policy/sample.manifest")
  add_dependencies(${t} elf_sample)
endforeach()
