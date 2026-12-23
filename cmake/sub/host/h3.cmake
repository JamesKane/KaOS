# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# Tier H3 (LLD-12.2): libsys-host, its programs and its tests.
include(${S}/cmake/KaosHostProgram.cmake)
set(H ${S}/system/runtime/syshost)

# In a program: the runtime, its start, and the ABI with the host's syscall.h before the kernel's.
add_library(kaos_syshost_rt STATIC ${H}/rt.cpp)
target_include_directories(kaos_syshost_rt BEFORE PUBLIC ${H}/include ${S}/kernel/include)
target_link_libraries(kaos_syshost_rt PUBLIC Threads::Threads)
add_library(kaos_syshost_program OBJECT ${H}/program.cpp)
target_link_libraries(kaos_syshost_program PUBLIC kaos_syshost_rt)

# In a test.
add_library(kaos_syshost STATIC ${H}/syshost.cpp)
target_link_libraries(kaos_syshost PUBLIC kaos_syshost_rt kaos_core_host kaos_bootfs_writer kaos_boot_facts)
target_compile_definitions(kaos_syshost PRIVATE
  KAOS_HOST_PROGRAMS="${KAOS_HOST_PROGRAMS}" KAOS_HOST_STUBS="${KAOS_HOST_STUBS}")

# ---- P1's programs, from the sources of tests/qemu/programs ----
set(Q ${S}/tests/qemu/programs)
add_library(p1_host STATIC ${Q}/p1.cpp ${Q}/loader.cpp ${S}/tests/h3/programs/p1_host.cpp)
target_include_directories(p1_host PUBLIC ${Q})
target_link_libraries(p1_host PUBLIC kaos_syshost_rt kaos_bootfs kaos_ring)
foreach(p IN ITEMS waits addr addrpeer ipc ipcpeer statuses ring ringpeer deaths deathspeer pager pagepeer tree treepeer)
  kaos_host_program(${p} SOURCES ${Q}/${p}.cpp LIBS p1_host)
endforeach()
kaos_add_h3(h3_calls SOURCES ${S}/tests/h3/calls_test.cpp
  PROGRAMS waits addr addrpeer ipc ipcpeer statuses ring ringpeer deaths deathspeer pager pagepeer tree treepeer
  DEFINES KAOS_ABI_TESTS="${S}/tests/abi" KAOS_MANIFESTS="${S}/tests/qemu/manifests")

# ---- What libsys-host itself promises ----
kaos_host_program(probe SOURCES ${S}/tests/h3/programs/probe.cpp LIBS p1_host)
kaos_add_h3(h3_port SOURCES ${S}/tests/h3/port_test.cpp PROGRAMS probe)

foreach(c IN ITEMS
    "flush-lost|port|fill_flush|a read of a mapping that had ended"
    "writable-early|port|dirty|D is not set for the pages written"
    "no-flush-on-full|port|max_map|the host refuses a mapping"
    "no-foreign-word|port|private_memory|addr_wa"
    "resume-ignored|port|resume_at|the fault came again"
    "real-clock|port|warp|no end after"
    "reap-late|ends|kill|processes were left"
    "dead-ignored|ends|crash_flush|no end after")
  string(REPLACE "|" ";" c "${c}")
  list(GET c 0 name)
  list(GET c 1 suite)
  list(GET c 2 case)
  list(GET c 3 regex)
  kaos_h3_control(h3_port ${name} ${suite} ${case} "${regex}")
endforeach()
# Its coverage profile is written though it is killed (h3.finish).
kaos_host_program(covered SOURCES ${S}/tests/h3/programs/probe.cpp LIBS p1_host)
target_compile_options(prog_covered PRIVATE -fprofile-instr-generate -fcoverage-mapping)
target_link_options(prog_covered PRIVATE -fprofile-instr-generate)
add_dependencies(h3_port prog_covered)
kaos_h3_control(h3_calls status calls waits "a status that call-statuses.txt does not have")
if(NOT KAOS_HOST_SANITIZE)
  # Of the C library's malloc: a sanitizer's own has a lock for each size.
  kaos_h3_control(h3_port no-pc-test port preempt_malloc "no end after")
  kaos_h3_control(h3_port no-finish ends covered "no coverage profile")
elseif(KAOS_HOST_SANITIZE MATCHES "address")
  kaos_h3_control(h3_port no-finish ends finish "a leak that was not reported")
endif()

# ---- What KaOS code may take from the host (§4.6) ----
get_property(programs GLOBAL PROPERTY KAOS_HOST_PROGRAM_LIST)
set(objects "")
foreach(p IN LISTS programs)
  list(APPEND objects $<TARGET_OBJECTS:${p}>)
endforeach()
add_test(NAME check_host_symbols COMMAND ${Python3_EXECUTABLE} ${S}/tools/check/check-host-symbols
  --nm ${CMAKE_NM} --allow mallopt ${objects} $<TARGET_OBJECTS:p1_host>
  $<TARGET_OBJECTS:kaos_bootfs> COMMAND_EXPAND_LISTS)
# Its control: a test's own object, which has threads and files.
add_test(NAME check_host_symbols.control COMMAND ${Python3_EXECUTABLE}
  ${S}/tools/check/check-host-symbols --nm ${CMAKE_NM} $<TARGET_OBJECTS:h3_port> COMMAND_EXPAND_LISTS)
set_tests_properties(check_host_symbols PROPERTIES LABELS h3)
set_tests_properties(check_host_symbols.control PROPERTIES LABELS h3
  PASS_REGULAR_EXPRESSION "symbol\\(s\\) that KaOS code may not have")

add_executable(host_run ${S}/tools/host_run/main.cpp)
target_link_libraries(host_run PRIVATE kaos_syshost)
