# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# Included by CTest (TEST_INCLUDE_FILES) for each kaos_add_ktest executable: one test per
# suite in the list its POST_BUILD step wrote. Before the first build there is no list; the
# executable then shows as one test that fails with "not built".
if(NOT EXISTS "${KTEST_LIST}")
  add_test("${KTEST_NAME}.not-built" "${KTEST_EXE}" --list)
  return()
endif()
file(STRINGS "${KTEST_LIST}" cases)
set(suites "")
foreach(c IN LISTS cases)
  string(REGEX REPLACE "/.*" "" s "${c}")
  list(APPEND suites "${s}")
endforeach()
list(REMOVE_DUPLICATES suites)
foreach(s IN LISTS suites)
  add_test("${KTEST_NAME}.${s}" ${KTEST_LAUNCH} "${KTEST_EXE}" --suite "${s}")
  set_tests_properties("${KTEST_NAME}.${s}" PROPERTIES LABELS "ktest;${KTEST_LABELS}")
  if(KTEST_ALONE)
    set_tests_properties("${KTEST_NAME}.${s}" PROPERTIES RUN_SERIAL ON)
  endif()
endforeach()
