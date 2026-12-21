# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# cmake -DEXE=<model exe> -DEXPECTED=<file> -P model_cases.cmake (LLD-02.8 §5.4): the case
# table kaos_add_model parsed at configure time equals `<exe> --list`, so no case goes
# unregistered because the parse missed it.
execute_process(COMMAND ${EXE} --list OUTPUT_VARIABLE listed RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "${EXE} --list failed (${rc})")
endif()
file(READ ${EXPECTED} parsed)
if(NOT listed STREQUAL parsed)
  message(FATAL_ERROR "the case table and the registered tests differ: reconfigure, or fix the "
                      "table's layout\n--- ${EXE} --list\n${listed}--- registered\n${parsed}")
endif()
message(STATUS "${EXE}: the registered cases match --list")
