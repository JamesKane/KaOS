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
set(card_flaw SOURCES ${board_tests}/card_test.cpp ${image_sources} INCLUDES ${IMG} LIBS kaos_bootfs)
kaos_h1_control(card_test chain KAOS_IMAGE_FLAW_SHORT_CHAIN card files "FAIL .*read_card" ${card_flaw})
kaos_h1_control(card_test second KAOS_IMAGE_FLAW_SECOND_PLACE card tables "FAIL .*read_card" ${card_flaw})
kaos_h1_control(card_test time KAOS_IMAGE_FLAW_TIME card same "FAIL .*same_bytes" ${card_flaw})
kaos_h1_control(card_test words KAOS_IMAGE_FLAW_ANY_WORD script words "FAIL .*does not write" ${card_flaw})
kaos_h1_control(card_test order KAOS_TEST_FLAW_ONE_KEY script order "FAIL .*keys" ${card_flaw})
foreach(c IN ITEMS chain second time words order)
  target_compile_definitions(card_test_flaw_${c} PRIVATE KAOS_BOARDS="${S}/system/boot/boards")
endforeach()
