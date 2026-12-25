# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The SD card and the board harness (LLD-12.3 §8.1, LLD-12.4 §8): what needs no board and no QEMU.
set(IMG ${S}/tools/mkimage)
set(image_sources ${IMG}/script.cpp ${IMG}/card.cpp)
add_library(kaos_image STATIC ${image_sources})
target_include_directories(kaos_image PUBLIC ${IMG})
target_link_libraries(kaos_image PUBLIC kaos_bootfs)
target_sources(mkimage PRIVATE ${IMG}/commands.cpp)
target_link_libraries(mkimage PRIVATE kaos_image)

set(board_tests ${S}/tests/host/boards)
kaos_add_ktest(card_test SOURCES ${board_tests}/card_test.cpp LIBS kaos_image LABELS h1)
target_compile_definitions(card_test PRIVATE KAOS_BOARDS="${S}/system/boot/boards")
# The Orange Pi RV2's devicetree.
set(tree_sources ${board_tests}/tree_test.cpp ${S}/tests/host/boot/facts_dump.cpp)
kaos_add_ktest(tree_test SOURCES ${tree_sources} LIBS kaos_boot_facts kaos_devicegraph LABELS h1)
kaos_h1_control(tree_test record KAOS_TEST_FLAW_NO_RECORD tree facts "FAIL .*panic record's page"
  SOURCES ${tree_sources} LIBS kaos_boot_facts kaos_devicegraph)
target_compile_definitions(tree_test PRIVATE KAOS_SOURCE="${S}")
target_compile_definitions(tree_test_flaw_record PRIVATE KAOS_SOURCE="${S}")

# sd-write, over recorded texts of /sys and over a plain file.
find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
foreach(c IN ITEMS "" mounted holes)
  set(name sd-write)
  set(control "")
  if(c)
    set(name sd-write.control-${c})
    set(control --control ${c})
  endif()
  add_test(NAME ${name} COMMAND ${Python3_EXECUTABLE} ${board_tests}/sd_write_test
    --mkimage $<TARGET_FILE:mkimage> --workdir ${CMAKE_BINARY_DIR}/${name} ${control})
  set_tests_properties(${name} PROPERTIES LABELS h1)
endforeach()
set_tests_properties(sd-write.control-mounted PROPERTIES PASS_REGULAR_EXPRESSION "sdb1 is mounted at /run/media")
set_tests_properties(sd-write.control-holes PROPERTIES PASS_REGULAR_EXPRESSION "the two FATs")

# board-run and its file server, with a fake board (LLD-12.4 §8).
set(boardrun ${Python3_EXECUTABLE} ${board_tests}/boardrun_test --mkimage $<TARGET_FILE:mkimage> --workdir)
foreach(suite IN ITEMS Runs Rules Tftp)
  add_test(NAME boardrun.${suite} COMMAND ${boardrun} ${CMAKE_BINARY_DIR}/boardrun.${suite} ${suite})
  set_tests_properties(boardrun.${suite} PROPERTIES LABELS h1 TIMEOUT 180)
endforeach()
set_tests_properties(boardrun.Runs PROPERTIES RUN_SERIAL ON) # its boards have a second for their answers
foreach(c IN ITEMS anyend-fail anyend-hang anyend-reset twice anyid forbid due nolock lastack)
  set(often "")
  if(c STREQUAL "twice") # the board must ask again before the runner has closed its server
    set(often ${Python3_EXECUTABLE} ${S}/tools/check/often 10 -)
  endif()
  add_test(NAME boardrun.control-${c}
    COMMAND ${often} ${boardrun} ${CMAKE_BINARY_DIR}/boardrun.control-${c} --control ${c})
  set_tests_properties(boardrun.control-${c} PROPERTIES LABELS h1 TIMEOUT 120)
endforeach()

set(card_flaw SOURCES ${board_tests}/card_test.cpp ${image_sources} INCLUDES ${IMG} LIBS kaos_bootfs)
kaos_h1_control(card_test chain KAOS_IMAGE_FLAW_SHORT_CHAIN card files "FAIL .*read_card" ${card_flaw})
kaos_h1_control(card_test second KAOS_IMAGE_FLAW_SECOND_PLACE card tables "FAIL .*read_card" ${card_flaw})
kaos_h1_control(card_test time KAOS_IMAGE_FLAW_TIME card same "FAIL .*same_bytes" ${card_flaw})
kaos_h1_control(card_test words KAOS_IMAGE_FLAW_ANY_WORD script words "FAIL .*does not write" ${card_flaw})
kaos_h1_control(card_test order KAOS_TEST_FLAW_ONE_KEY script order "FAIL .*keys" ${card_flaw})
foreach(c IN ITEMS chain second time words order)
  target_compile_definitions(card_test_flaw_${c} PRIVATE KAOS_BOARDS="${S}/system/boot/boards")
endforeach()
