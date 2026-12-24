# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# P2.kfscore: KFS's format, its engine and the disk that loses power, all on the host
# (LLD-06.3, LLD-06.4, LLD-12.5).
set(storage_tests ${S}/tests/host/storage)
set(KAOS_UCD_DIR "/usr/share/unicode/ucd" CACHE PATH "The Unicode Character Database, for lib/unicode's tests")

add_library(kaos_unicode STATIC ${S}/lib/unicode/src/unicode.cpp)
target_include_directories(kaos_unicode PUBLIC ${S}/lib/unicode/include)
kaos_add_ktest(unicode_test SOURCES ${storage_tests}/unicode_test.cpp LIBS kaos_unicode LABELS h1)
target_compile_definitions(unicode_test PRIVATE KAOS_UCD_DIR="${KAOS_UCD_DIR}")

# ---- lib/kfs: the format (LLD-06.3) ----
set(KAOS_KFS_FORMAT ${S}/lib/kfs/src/node.cpp ${S}/lib/kfs/src/key.cpp)
set(kfs_includes ${S}/lib/kfs/include ${S}/lib/unicode/include ${S}/lib/bootfs/include)
add_library(kaos_kfs STATIC ${KAOS_KFS_FORMAT})
target_include_directories(kaos_kfs PUBLIC ${S}/lib/kfs/include)
target_link_libraries(kaos_kfs PUBLIC kaos_unicode kaos_bootfs)
kaos_add_ktest(kfs_format_test SOURCES ${storage_tests}/kfs_format_test.cpp LIBS kaos_kfs LABELS h1)
set(kfs_format SOURCES ${storage_tests}/kfs_format_test.cpp ${KAOS_KFS_FORMAT} ${S}/lib/unicode/src/unicode.cpp
  INCLUDES ${kfs_includes})
kaos_h1_control(kfs_format_test sign KAOS_KFS_FLAW_SIGN kfs_key order "FAIL .*kfs_format_test.cpp:[0-9]+ .a < b" ${kfs_format})
kaos_h1_control(kfs_format_test split KAOS_KFS_FLAW_SPLIT kfs_node random_edits "FAIL .*same.other, right" ${kfs_format})
kaos_h1_control(kfs_format_test order KAOS_KFS_FLAW_NO_ORDER kfs_node checks "FAIL .*with.16384 - 1, 30. == Damage::Order" ${kfs_format})
if(NOT KAOS_HOST_SANITIZE MATCHES "thread")
  kaos_fuzz(kfs_format KAOS_KFS_FLAW_NO_PLACE "ERROR: AddressSanitizer|ERROR: libFuzzer: deadly signal"
    SOURCES ${storage_tests}/kfs_format_fuzz.cpp ${KAOS_KFS_FORMAT} ${S}/lib/unicode/src/unicode.cpp
    INCLUDES ${kfs_includes})
endif()
