# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The registrar's parts on the host (LLD-03.4 §8, LLD-03.5 §8).

# ---- Sniffer rules ----
set(sniff_sources ${S}/system/libs/sniff/src/sniff.cpp)
kaos_add_ktest(sniff_test SOURCES ${S}/tests/host/sniff/sniff_test.cpp ${sniff_sources} LABELS h1)
target_include_directories(sniff_test PRIVATE ${S}/system/libs/sniff/include)
if(NOT KAOS_HOST_SANITIZE MATCHES "thread")
  kaos_fuzz(sniff KAOS_SNIFF_FLAW_NO_END "ERROR: AddressSanitizer|runtime error"
    SOURCES ${S}/tests/host/sniff/sniff_fuzz.cpp ${sniff_sources} INCLUDES ${S}/system/libs/sniff/include)
endif()

# ---- What a program asks for, who it is, and what it gets; tools/mkmanifest ----
set(policy_sources ${S}/system/libs/policy/src/policy.cpp)
set(policy_includes ${S}/system/libs/policy/include)
set(sample_rsrc ${CMAKE_BINARY_DIR}/policy-sample.rsrc)
add_custom_command(OUTPUT ${sample_rsrc}
  COMMAND ${Python3_EXECUTABLE} ${S}/tools/mkmanifest ${S}/tests/data/policy/sample.manifest ${sample_rsrc}
  DEPENDS ${S}/tools/mkmanifest ${S}/tests/data/policy/sample.manifest VERBATIM)
add_custom_target(policy_sample DEPENDS ${sample_rsrc})
kaos_add_ktest(policy_test SOURCES ${S}/tests/host/policy/policy_test.cpp ${policy_sources}
  LIBS message_kit LABELS h1)
target_include_directories(policy_test PRIVATE ${policy_includes})
target_compile_definitions(policy_test PRIVATE KAOS_SAMPLE_RSRC="${sample_rsrc}")
add_dependencies(policy_test policy_sample)
foreach(c IN ITEMS
    "system-anywhere|SYSTEM_ANYWHERE|decide|a program that is not the system's has a system need"
    "signature-alone|SIGNATURE_ALONE|identity|i.what == What::New"
    "one-record|SIGNATURE_ALONE|update|whoever can write a file in /home has what its owner allowed")
  string(REPLACE "|" ";" c "${c}")
  list(POP_FRONT c name flaw case regex)
  add_executable(policy_test_flaw_${name} ${S}/tests/host/policy/policy_test.cpp ${policy_sources}
    $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_include_directories(policy_test_flaw_${name} PRIVATE ${policy_includes})
  target_link_libraries(policy_test_flaw_${name} PRIVATE kaos_ktest message_kit)
  target_compile_definitions(policy_test_flaw_${name} PRIVATE KAOS_POLICY_FLAW_${flaw}=1
    KAOS_SAMPLE_RSRC="${sample_rsrc}")
  add_test(NAME policy_test.control-${name}
    COMMAND $<TARGET_FILE:policy_test_flaw_${name}> --suite policy --case ${case})
  set_tests_properties(policy_test.control-${name} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${regex}")
endforeach()
if(NOT KAOS_HOST_SANITIZE MATCHES "thread")
  kaos_fuzz(policy KAOS_POLICY_FLAW_NO_COUNT "ERROR: libFuzzer: deadly signal"
    SOURCES ${S}/tests/host/policy/policy_fuzz.cpp ${policy_sources} ${KAOS_BE_MESSAGE_SOURCES}
    INCLUDES ${policy_includes} ${KAOS_KIT_HEADERS} ${S}/kernel/include)
endif()

# ---- The registrar without its threads and messages ----
set(R ${S}/system/servers/registrar)
set(registrar_includes ${policy_includes} ${S}/system/libs/lookup/include
  ${S}/system/libs/debugclient/include ${S}/system/libs/fs/include ${S}/system/libs/sniff/include)
set(registrar_parts ${S}/tests/host/registrar/registrar_test.cpp ${R}/lookups.cpp ${R}/mime.cpp ${R}/mounts.cpp ${R}/programs.cpp
  ${R}/recent.cpp ${R}/requests.cpp ${R}/roster.cpp ${policy_sources} ${sniff_sources} ${KAOS_BE_SUPPORT_SOURCES})
kaos_add_ktest(registrar_test SOURCES ${registrar_parts} LIBS looper_kit LABELS h1)
target_include_directories(registrar_test PRIVATE ${registrar_includes})
foreach(c IN ITEMS
    "any-thread|ANY_THREAD|reg|fields|a field of the wrong type is taken"
    "dots|DOTS|reg_mime|names|a name that is no type is a path"
    "place|PLACE|reg_mime|claims|a program outside /apps has the documents of one inside"
    "claimed-rules|CLAIMED_RULES|reg_mime|guess|a claimed rule takes the system.s files"
    "any-recent|ANY_RECENT|reg|recent|a program sees what another opened"
    "push-out|PUSH_OUT|reg|recent|one program pushes out the others. entries"
    "late-start|LATE_START|reg_roster|early|a program that registered early is not known as running"
    "version|VERSION|reg|resolve|a copy in /home takes a program's place"
    "believed|BELIEVED|reg_roster|identity|a confined program's child is Mail"
    "any-net|ANY_NET|reg_lookup|allowed|a program without a net need has the network"
    "old-badge|OLD_BADGE|reg_lookup|waits|a badge of the service.s last life is given"
    "no-limit|NO_LIMIT|reg_lookup|waits|a team waits without a limit"
    "runs-cache|RUNS_CACHE|reg_mounts|table|a program can run what it wrote"
    "config|CONFIG|reg_mounts|table|files:home has the policy file"
    "any-boot|ANY_BOOT|reg_roster|file|a koid of another boot is taken for a team")
  string(REPLACE "|" ";" c "${c}")
  list(POP_FRONT c name flaw suite case regex)
  add_executable(registrar_test_flaw_${name} ${registrar_parts} $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_include_directories(registrar_test_flaw_${name} PRIVATE ${registrar_includes})
  target_link_libraries(registrar_test_flaw_${name} PRIVATE kaos_ktest looper_kit)
  target_compile_definitions(registrar_test_flaw_${name} PRIVATE KAOS_REGISTRAR_FLAW_${flaw}=1)
  add_test(NAME registrar_test.control-${name}
    COMMAND $<TARGET_FILE:registrar_test_flaw_${name}> --suite ${suite} --case ${case})
  set_tests_properties(registrar_test.control-${name} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${regex}")
endforeach()
