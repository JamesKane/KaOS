# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# kaos_add_ktest(<exe> SOURCES <src...> [LIBS <lib...>] [LABELS <label...>]) (LLD-12.6 §4.7):
# a host executable linked with the hosted ktest runner, and one CTest test per suite,
# `<exe>.<suite>` running `<exe> --suite <suite>`. The suites are discovered at build time by
# running `<exe> --list` (as gtest_discover_tests does), so a failing suite is named in the
# CTest summary and a new case needs no CMake change.
include_guard(GLOBAL)

if(NOT TARGET kaos_ktest_hosted)
  add_library(kaos_ktest INTERFACE)
  target_include_directories(kaos_ktest INTERFACE ${KAOS_SRC}/lib/ktest/include)
  add_library(kaos_ktest_hosted OBJECT ${KAOS_SRC}/lib/ktest/hosted/runner.cpp)
  target_link_libraries(kaos_ktest_hosted PUBLIC kaos_ktest)
endif()

set(KAOS_KTEST_DISCOVER ${CMAKE_CURRENT_LIST_DIR}/KaosKtestDiscover.cmake)

# ALONE: no other test runs meanwhile, for one that compares times.
function(kaos_add_ktest exe)
  cmake_parse_arguments(K "ALONE" "" "SOURCES;LIBS;LABELS" ${ARGN})
  add_executable(${exe} ${K_SOURCES} $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(${exe} PRIVATE kaos_ktest ${K_LIBS})
  kaos_model_launcher(launch "${KAOS_MODEL_MEMORY_MAX}")
  set(list_file ${CMAKE_CURRENT_BINARY_DIR}/${exe}.ktest-list)
  add_custom_command(TARGET ${exe} POST_BUILD
    COMMAND $<TARGET_FILE:${exe}> --list > ${list_file}
    BYPRODUCTS ${list_file}
    COMMENT "Listing the ktest cases of ${exe}"
    VERBATIM)
  # At ctest time: register one test per suite from the list written at build time.
  set(include_file ${CMAKE_CURRENT_BINARY_DIR}/${exe}.ktest-include.cmake)
  file(GENERATE OUTPUT ${include_file} CONTENT
"set(KTEST_EXE \"$<TARGET_FILE:${exe}>\")
set(KTEST_NAME \"${exe}\")
set(KTEST_LIST \"${list_file}\")
set(KTEST_LAUNCH \"${launch}\")
set(KTEST_LABELS \"${K_LABELS}\")
set(KTEST_ALONE \"${K_ALONE}\")
include(\"${KAOS_KTEST_DISCOVER}\")
")
  set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES ${include_file})
endfunction()
