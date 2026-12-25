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

# ---- The engine (LLD-06.4): system/libs/kfs, on the host ----
set(KAOS_KFS_ENGINE ${S}/system/libs/kfs/src/tree.cpp ${S}/system/libs/kfs/src/space.cpp
  ${S}/system/libs/kfs/src/commit.cpp ${S}/system/libs/kfs/src/mount.cpp ${S}/system/libs/kfs/src/ops.cpp
  ${S}/system/libs/kfs/src/data.cpp ${S}/system/libs/kfs/src/check.cpp
  ${S}/system/libs/kfs/src/scrub.cpp ${S}/system/libs/kfs/src/repair.cpp)
add_library(kaos_kfs_engine STATIC ${KAOS_KFS_ENGINE})
target_include_directories(kaos_kfs_engine PUBLIC ${S}/system/libs/kfs/include)
target_link_libraries(kaos_kfs_engine PUBLIC kaos_kfs)

# ---- system/libs/query: the text of a query (LLD-06.5) ----
set(KAOS_QUERY ${S}/system/libs/query/src/parse.cpp ${S}/system/libs/query/src/evaluate.cpp
  ${S}/system/libs/query/src/plan.cpp)
add_library(kaos_query STATIC ${KAOS_QUERY})
target_include_directories(kaos_query PUBLIC ${S}/system/libs/query/include)
target_link_libraries(kaos_query PUBLIC kaos_kfs)
kaos_add_ktest(query_test SOURCES ${storage_tests}/query_test.cpp LIBS kaos_query LABELS h1)

if(NOT KAOS_HOST_SANITIZE MATCHES "thread")
  # `query.fuzz.parse`, `query.fuzz.pattern`. The control: a `*` that goes back to all earlier ones.
  kaos_fuzz(query KAOS_QUERY_FLAW_ALL_STARS "ERROR: libFuzzer: deadly signal|ERROR: libFuzzer: timeout"
    SOURCES ${storage_tests}/query_fuzz.cpp ${KAOS_QUERY} ${S}/lib/kfs/src/key.cpp ${S}/lib/unicode/src/unicode.cpp
    INCLUDES ${S}/system/libs/query/include ${kfs_includes})
endif()
add_library(kaos_blocksim STATIC ${S}/tests/libs/blocksim/blocksim.cpp)
target_include_directories(kaos_blocksim PUBLIC ${S}/tests/libs/blocksim)
target_link_libraries(kaos_blocksim PUBLIC kaos_kfs_engine)
# The tests write operations as `{.kind = ..., .a = ...}`: the fields left out are meant.
target_compile_options(kaos_blocksim INTERFACE -Wno-missing-designated-field-initializers)
kaos_add_ktest(dates_test SOURCES ${storage_tests}/dates_test.cpp ${S}/system/kits/storage/Dates.cpp LABELS h1)
kaos_add_ktest(kfs_engine_test SOURCES ${storage_tests}/kfs_engine_test.cpp LIBS kaos_blocksim LABELS h1)
kaos_add_ktest(kfs_crash_test SOURCES ${storage_tests}/kfs_crash_test.cpp LIBS kaos_blocksim LABELS h1)

# The controls (LLD-12.5 §8): each flaw is a build of the engine that must be caught.
set(kfs_whole ${KAOS_KFS_ENGINE} ${KAOS_KFS_FORMAT} ${S}/lib/unicode/src/unicode.cpp
  ${S}/tests/libs/blocksim/blocksim.cpp)
set(kfs_whole_includes ${kfs_includes} ${S}/system/libs/kfs/include ${S}/tests/libs/blocksim)
function(kaos_kfs_control test name define suite case says)
  kaos_h1_control(${test} ${name} ${define} ${suite} ${case} "${says}"
    SOURCES ${storage_tests}/${test}.cpp ${kfs_whole} INCLUDES ${kfs_whole_includes} LIBS kaos_bootfs)
  target_compile_options(${test}_flaw_${name} PRIVATE -Wno-missing-designated-field-initializers)
endfunction()
set(cut "FAIL .*a state after a power cut is wrong")
kaos_kfs_control(kfs_crash_test no-flush KAOS_KFS_FLAW_NO_FLUSH kfs_crash written_out "${cut}")
kaos_kfs_control(kfs_crash_test no-fua KAOS_KFS_FLAW_NO_FUA kfs_crash written_out "${cut}")
kaos_kfs_control(kfs_crash_test flush-early KAOS_KFS_FLAW_FLUSH_EARLY kfs_crash written_out "${cut}")
kaos_kfs_control(kfs_crash_test free-early KAOS_KFS_FLAW_FREE_EARLY kfs_crash written_out "${cut}")
kaos_kfs_control(kfs_crash_test same-pair KAOS_KFS_FLAW_SAME_PAIR kfs_crash written_out "${cut}")
kaos_kfs_control(kfs_crash_test size-first KAOS_KFS_FLAW_SIZE_FIRST kfs_crash written_out "${cut}")
kaos_kfs_control(kfs_crash_test sync-early KAOS_KFS_FLAW_SYNC_EARLY kfs_crash written_out "${cut}")
kaos_kfs_control(kfs_crash_test orphan-lost KAOS_KFS_FLAW_ORPHAN_LOST kfs_crash written_out "${cut}")
kaos_kfs_control(kfs_crash_test in-place KAOS_KFS_FLAW_IN_PLACE kfs_crash written_out "${cut}")
kaos_kfs_control(kfs_crash_test fold-pair KAOS_KFS_FLAW_FOLD_PAIR kfs_crash worn "${cut}")
kaos_kfs_control(kfs_crash_test build-blind KAOS_KFS_FLAW_BUILD_BLIND kfs_crash index_build "lacks an entry|has an entry that no node gives")
kaos_kfs_control(kfs_engine_test cut-late KAOS_KFS_FLAW_CUT_LATE kfs_engine cut_steps "FAIL .*what was cut off is there again")
kaos_kfs_control(kfs_engine_test bad-again KAOS_KFS_FLAW_BAD_AGAIN kfs_engine worn_places "FAIL .*a bad place ended the volume")
kaos_kfs_control(kfs_engine_test no-heal KAOS_KFS_FLAW_NO_HEAL kfs_engine heal "FAIL .*what was read was not written again")
kaos_kfs_control(kfs_engine_test index KAOS_KFS_FLAW_INDEX_LATE kfs_engine random "has an entry for a name that is gone")
kaos_kfs_control(kfs_engine_test reserve KAOS_KFS_FLAW_NO_RESERVE kfs_engine full "FAIL ")
kaos_kfs_control(kfs_engine_test leak KAOS_KFS_FLAW_LEAK kfs_engine random "is lost: neither used nor free")
kaos_kfs_control(kfs_engine_test flush-retry KAOS_KFS_FLAW_FLUSH_RETRY kfs_engine disk_errors "FAIL .*a failed flush must end the commit")
kaos_kfs_control(kfs_engine_test data-sum KAOS_KFS_FLAW_NO_DATA_SUM kfs_engine flip "FAIL .*a flipped bit gave other data")
kaos_kfs_control(kfs_engine_test scrub-one-copy KAOS_KFS_FLAW_SCRUB_ONE_COPY kfs_engine scrub "FAIL .*stat.healed")

# The simulator's own tests.
kaos_add_ktest(blocksim_test SOURCES ${storage_tests}/blocksim_test.cpp LIBS kaos_blocksim LABELS h1)
kaos_h1_control(blocksim_test prefix KAOS_BLOCKSIM_FLAW_PREFIX sim_states loose_writes_have_no_order "FAIL .*States"
  SOURCES ${storage_tests}/blocksim_test.cpp ${S}/tests/libs/blocksim/blocksim.cpp
  INCLUDES ${S}/tests/libs/blocksim ${kfs_includes})
target_compile_options(blocksim_test_flaw_prefix PRIVATE -Wno-missing-designated-field-initializers)

# ---- The tools: mkfs.kfs, kfs_check ----
add_executable(mkfs.kfs ${S}/tools/kfs/mkfs.cpp)
target_link_libraries(mkfs.kfs PRIVATE kaos_kfs_engine)
add_executable(kfs_check ${S}/tools/kfs/kfs_check.cpp)
target_link_libraries(kfs_check PRIVATE kaos_kfs_engine)
# `kfs.repro` (LLD-06.3 §8): two images from one directory are equal, and kfs_check finds nothing.
add_test(NAME kfs.repro COMMAND ${CMAKE_COMMAND} -E env SOURCE_DATE_EPOCH=1798761600
  ${Python3_EXECUTABLE} ${storage_tests}/kfs_repro_test --mkfs $<TARGET_FILE:mkfs.kfs>
  --check $<TARGET_FILE:kfs_check> --root ${S}/docs/lld --workdir ${CMAKE_BINARY_DIR}/kfs-repro)
set_tests_properties(kfs.repro PROPERTIES LABELS h1)

# LLD-06.4 §8's kfs.commit: the commit's steps against a power cut at any of them.
kaos_add_model(model_kfs_commit SOURCES ${S}/tests/model/kfs/commit.cpp
  FLAWS kfs.commit.flaw.free-early kfs.commit.flaw.no-grace kfs.commit.flaw.no-flush
        kfs.commit.flaw.same-pair kfs.commit.flaw.flush-early kfs.commit.flaw.sync-early TIMEOUT 60)

# At night: every state of the crash runs, and more random workloads (LLD-12.5 §8).
if(NOT KAOS_HOST_SANITIZE)
  foreach(case IN ITEMS written_out random worn index_build)
    add_test(NAME kfs_crash_test.full.${case} COMMAND ${CMAKE_COMMAND} -E env KAOS_CRASH_FULL=1
      $<TARGET_FILE:kfs_crash_test> --suite kfs_crash --case ${case})
    set_tests_properties(kfs_crash_test.full.${case} PROPERTIES LABELS "ktest;fuzz-full" TIMEOUT 3600)
  endforeach()
  foreach(part RANGE 7) # all sequences of three operations (LLD-12.5 §4.3)
    add_test(NAME kfs_crash_test.full.sequences-${part} COMMAND ${CMAKE_COMMAND} -E env KAOS_CRASH_FULL=1
      KAOS_CRASH_PART=${part} $<TARGET_FILE:kfs_crash_test> --suite kfs_crash --case sequences)
    set_tests_properties(kfs_crash_test.full.sequences-${part} PROPERTIES LABELS "ktest;fuzz-full" TIMEOUT 7200)
  endforeach()
endif()

# ---- The file protocol's server library (LLD-06.2) ----
set(FSS ${S}/system/libs/fsserver)
set(fs_includes ${S}/system/libs/fs/include ${FSS}/include ${S}/kernel/include)
set(KAOS_FSSERVER ${FSS}/src/core.cpp ${FSS}/src/walk.cpp ${FSS}/src/query.cpp ${FSS}/src/notices.cpp)
add_library(kaos_fsserver STATIC ${KAOS_FSSERVER})
target_include_directories(kaos_fsserver PUBLIC ${fs_includes})
target_link_libraries(kaos_fsserver PUBLIC kaos_query kaos_ring)
add_library(kaos_fstest INTERFACE)
target_include_directories(kaos_fstest INTERFACE ${S}/tests/libs/fstest ${S}/system/kits/support/headers)
target_link_libraries(kaos_fstest INTERFACE kaos_fsserver)
target_compile_options(kaos_fstest INTERFACE -Wno-missing-designated-field-initializers -Wno-four-char-constants)
kaos_add_ktest(fs_core_test SOURCES ${storage_tests}/fs_core_test.cpp LIBS kaos_fstest LABELS h1)
function(kaos_fs_control name define suite case says)
  kaos_h1_control(fs_core_test ${name} ${define} ${suite} ${case} "${says}"
    SOURCES ${storage_tests}/fs_core_test.cpp ${KAOS_FSSERVER}
    INCLUDES ${fs_includes} ${S}/tests/libs/fstest ${S}/system/kits/support/headers LIBS kaos_query kaos_ring)
  target_compile_options(fs_core_test_flaw_${name} PRIVATE -Wno-missing-designated-field-initializers
    -Wno-four-char-constants)
endfunction()
if(NOT KAOS_HOST_SANITIZE MATCHES "thread")
  # `fs.fuzz.calls`. The control: REMOVE does not look at the rights.
  kaos_fuzz(fs_calls KAOS_FS_FLAW_RIGHTS "ERROR: libFuzzer: deadly signal"
    SOURCES ${storage_tests}/fs_calls_fuzz.cpp ${KAOS_FSSERVER} ${KAOS_QUERY} ${KAOS_KFS_FORMAT}
      ${S}/lib/unicode/src/unicode.cpp
    INCLUDES ${fs_includes} ${S}/tests/libs/fstest ${S}/system/kits/support/headers
      ${S}/system/libs/query/include ${kfs_includes} ${S}/lib/ring/include ${S}/lib/sync/include)
  foreach(t fs_calls_fuzz fs_calls_fuzz_flaw)
    target_compile_options(${t} PRIVATE -Wno-missing-designated-field-initializers -Wno-four-char-constants)
  endforeach()
endif()
kaos_fs_control(dotdot KAOS_FS_FLAW_DOTDOT fs_floor random "FAIL .*inside")
kaos_fs_control(rights KAOS_FS_FLAW_RIGHTS fs_rights each "FAIL .*refused == should")
kaos_fs_control(grow KAOS_FS_FLAW_GROW fs_grow pairs "FAIL .*gave the file more rights")
kaos_fs_control(foreign KAOS_FS_FLAW_FOREIGN fs_export kinds "FAIL .*false. == B_BAD_VALUE")
kaos_fs_control(lost KAOS_FS_FLAW_NO_LOST fs_restart adopt "FAIL .*lost writes are told")

# ---- The page cache (LLD-06.8), under the engine and over a kernel that stops at a wrong touch ----
add_library(kaos_pagecache STATIC ${FSS}/src/pages.cpp)
target_include_directories(kaos_pagecache PUBLIC ${FSS}/include)
kaos_add_ktest(cache_test SOURCES ${storage_tests}/cache_test.cpp LIBS kaos_blocksim kaos_pagecache LABELS h1)
target_include_directories(cache_test PRIVATE ${S}/tests/libs/fstest)
function(kaos_cache_control name define case says)
  kaos_h1_control(cache_test ${name} ${define} cache ${case} "${says}"
    SOURCES ${storage_tests}/cache_test.cpp ${kfs_whole} ${FSS}/src/pages.cpp
    INCLUDES ${kfs_whole_includes} ${FSS}/include ${S}/tests/libs/fstest LIBS kaos_bootfs)
  target_compile_options(cache_test_flaw_${name} PRIVATE -Wno-missing-designated-field-initializers)
endfunction()
# Caught at the server's own touch, or at a fault that brings no page because the cache believes it has it.
kaos_cache_control(there-late KAOS_CACHE_FLAW_THERE_LATE touch "a touch of a page that is not there|FAIL .*FakePages::load")
kaos_cache_control(scan-late KAOS_CACHE_FLAW_SCAN_LATE store_during_copy "FAIL .*a store during the copy is on the disk")
kaos_cache_control(trust-kernel KAOS_CACHE_FLAW_TRUST_KERNEL supplied_dirty "FAIL .*trim.1000, true. == 0")
kaos_cache_control(refs-ignored KAOS_CACHE_FLAW_REFS_IGNORED unmapped "FAIL .*a mapping is there, and the file counts as stable")
kaos_cache_control(no-zeros KAOS_CACHE_FLAW_NO_ZEROS tail "FAIL .*bytes from behind the old end are in the file")
kaos_cache_control(one-reader KAOS_CACHE_FLAW_ONE_READER read_ahead "FAIL .*several readers spoil it")
if(NOT KAOS_HOST_SANITIZE)
  add_test(NAME cache_test.full COMMAND ${CMAKE_COMMAND} -E env KAOS_CACHE_FULL=1 $<TARGET_FILE:cache_test>)
  set_tests_properties(cache_test.full PROPERTIES LABELS "ktest;fuzz-full" TIMEOUT 3600)
endif()

# The KFS server's volume: the protocol's library over the engine and the cache.
kaos_add_ktest(kfs_volume_test SOURCES ${storage_tests}/kfs_volume_test.cpp ${S}/system/servers/kfs/volume.cpp
  LIBS kaos_blocksim kaos_pagecache kaos_fstest LABELS h1)
function(kaos_volume_control name define case says)
  kaos_h1_control(kfs_volume_test ${name} ${define} kfs_volume ${case} "${says}"
    SOURCES ${storage_tests}/kfs_volume_test.cpp ${S}/system/servers/kfs/volume.cpp ${kfs_whole}
      ${FSS}/src/pages.cpp ${KAOS_FSSERVER} ${KAOS_QUERY}
    INCLUDES ${kfs_whole_includes} ${fs_includes} ${S}/system/libs/query/include
      ${S}/tests/libs/fstest ${S}/system/kits/support/headers LIBS kaos_bootfs kaos_ring)
  target_compile_options(kfs_volume_test_flaw_${name} PRIVATE -Wno-missing-designated-field-initializers
    -Wno-four-char-constants)
endfunction()
kaos_volume_control(one-go KAOS_KFS_FLAW_ONE_GO stall "FAIL .*copies more than 1 MiB")
kaos_volume_control(size-first KAOS_KFS_FLAW_SIZE_FIRST numbers "FAIL .*a write is lost")
kaos_volume_control(one-class KAOS_KFS_FLAW_ONE_CLASS classes "FAIL .*a scan is in the class")
kaos_volume_control(ask-again KAOS_KFS_FLAW_ASK_AGAIN fault_storm "FAIL .*asked again")
kaos_volume_control(one-by-one KAOS_KFS_FLAW_ONE_BY_ONE fault_storm "FAIL .*asked again")
kaos_volume_control(no-room-wait KAOS_KFS_FLAW_NO_ROOM_WAIT room_comes "FAIL .*while its room comes back")
kaos_volume_control(bury-one KAOS_KFS_FLAW_BURY_ONE churn "FAIL .*deleted files pile up")
kaos_volume_control(no-room-asked KAOS_KFS_FLAW_NO_ROOM_ASKED mapped_room "FAIL .*without room for it")
# Queries on it (LLD-06.5 §8).
set(kfs_query_sources ${storage_tests}/kfs_query_test.cpp ${S}/system/servers/kfs/volume.cpp)
kaos_add_ktest(kfs_query_test SOURCES ${kfs_query_sources}
  LIBS kaos_blocksim kaos_pagecache kaos_fstest LABELS h1)
function(kaos_query_control name define case says)
  kaos_h1_control(kfs_query_test ${name} ${define} kfs_query ${case} "${says}"
    SOURCES ${kfs_query_sources} ${kfs_whole} ${FSS}/src/pages.cpp ${KAOS_FSSERVER} ${KAOS_QUERY}
    INCLUDES ${kfs_whole_includes} ${fs_includes} ${S}/system/libs/query/include
      ${S}/tests/libs/fstest ${S}/system/kits/support/headers LIBS kaos_bootfs kaos_ring)
  target_compile_options(kfs_query_test_flaw_${name} PRIVATE -Wno-missing-designated-field-initializers
    -Wno-four-char-constants)
endfunction()
kaos_query_control(no-dedupe KAOS_QUERY_FLAW_NO_DEDUPE same "FAIL .*by plan")
kaos_query_control(sift-alone KAOS_QUERY_FLAW_SIFT_ALONE same "FAIL .*by plan")
kaos_query_control(no-fold KAOS_QUERY_FLAW_NO_FOLD fold "FAIL .*by index")
kaos_query_control(floor-memory KAOS_QUERY_FLAW_FLOOR_MEMORY floor "FAIL .*an entry from outside")
kaos_query_control(live-early KAOS_QUERY_FLAW_LIVE_EARLY live_commit "FAIL .*what a power cut can undo")
kaos_query_control(live-only-new KAOS_QUERY_FLAW_LIVE_ONLY_NEW live "FAIL .*the live answer")
if(NOT KAOS_HOST_SANITIZE)
  add_test(NAME kfs_query_test.full COMMAND ${CMAKE_COMMAND} -E env KAOS_QUERY_FULL=1 $<TARGET_FILE:kfs_query_test>)
  set_tests_properties(kfs_query_test.full PROPERTIES LABELS "ktest;fuzz-full" TIMEOUT 3600)
endif()
# Notices from it (LLD-06.6 §8).
set(kfs_notice_sources ${storage_tests}/kfs_notice_test.cpp ${S}/system/servers/kfs/volume.cpp)
kaos_add_ktest(kfs_notice_test SOURCES ${kfs_notice_sources}
  LIBS kaos_blocksim kaos_pagecache kaos_fstest LABELS h1 ALONE) # `flood` compares times
function(kaos_notice_control name define case says)
  kaos_h1_control(kfs_notice_test ${name} ${define} kfs_notice ${case} "${says}"
    SOURCES ${kfs_notice_sources} ${kfs_whole} ${FSS}/src/pages.cpp ${KAOS_FSSERVER} ${KAOS_QUERY}
    INCLUDES ${kfs_whole_includes} ${fs_includes} ${S}/system/libs/query/include
      ${S}/tests/libs/fstest ${S}/system/kits/support/headers LIBS kaos_bootfs kaos_ring)
  target_compile_options(kfs_notice_test_flaw_${name} PRIVATE -Wno-missing-designated-field-initializers
    -Wno-four-char-constants)
endfunction()
kaos_notice_control(move-as-two KAOS_NOTICE_FLAW_MOVE_AS_TWO each "FAIL .*rename: got")
kaos_notice_control(no-overflow KAOS_NOTICE_FLAW_NO_OVERFLOW replay "FAIL .*the picture has")
kaos_notice_control(flood-waits KAOS_NOTICE_FLAW_FLOOD_WAITS flood "FAIL .*makes the server slower")
kaos_notice_control(mapped-silent KAOS_NOTICE_FLAW_MAPPED_SILENT mapped "FAIL .*a write by a mapping is told so")
kaos_notice_control(each-stat KAOS_NOTICE_FLAW_EACH_STAT stat "FAIL .*each write is told")
if(NOT KAOS_HOST_SANITIZE)
  add_test(NAME kfs_notice_test.full COMMAND ${CMAKE_COMMAND} -E env KAOS_NOTICE_FULL=1 $<TARGET_FILE:kfs_notice_test>)
  set_tests_properties(kfs_notice_test.full PROPERTIES LABELS "ktest;fuzz-full" TIMEOUT 3600)
endif()

# ---- lib/pax: the attribute archive (LLD-06.9) ----
set(KAOS_PAX ${S}/lib/pax/src/writer.cpp ${S}/lib/pax/src/reader.cpp)
add_library(kaos_pax STATIC ${KAOS_PAX})
target_include_directories(kaos_pax PUBLIC ${S}/lib/pax/include)
kaos_add_ktest(pax_test SOURCES ${storage_tests}/pax_test.cpp LIBS kaos_pax LABELS h1)
set(pax_whole SOURCES ${storage_tests}/pax_test.cpp ${KAOS_PAX} INCLUDES ${S}/lib/pax/include)
kaos_h1_control(pax_test raw-equals KAOS_PAX_FLAW_RAW_EQUALS pax round "FAIL .*back.refused.empty" ${pax_whole})
kaos_h1_control(pax_test all-in-header KAOS_PAX_FLAW_ALL_IN_HEADER pax header "FAIL .*a header of" ${pax_whole})
add_executable(pax_tool ${storage_tests}/pax_tool.cpp)
target_link_libraries(pax_tool PRIVATE kaos_pax)
# `pax.others`, `pax.theirs`: against the host's GNU tar, bsdtar if it is there, and Python's tarfile.
add_test(NAME pax.others COMMAND ${Python3_EXECUTABLE} ${storage_tests}/pax_others_test
  --tool $<TARGET_FILE:pax_tool> --workdir ${CMAKE_BINARY_DIR}/pax-others)
set_tests_properties(pax.others PROPERTIES LABELS h1 FAIL_REGULAR_EXPRESSION "FAIL ")
if(NOT KAOS_HOST_SANITIZE MATCHES "thread")
  kaos_fuzz(pax KAOS_PAX_FLAW_NO_BOUND "ERROR: AddressSanitizer|ERROR: libFuzzer: deadly signal"
    SOURCES ${storage_tests}/pax_fuzz.cpp ${KAOS_PAX} INCLUDES ${S}/lib/pax/include)
endif()

# ---- Partition tables (LLD-06.2 §4.11) ----
set(PART ${S}/system/libs/partition)
add_library(kaos_partition STATIC ${PART}/src/partition.cpp)
target_include_directories(kaos_partition PUBLIC ${PART}/include)
kaos_add_ktest(partition_test SOURCES ${storage_tests}/partition_test.cpp LIBS kaos_partition LABELS h1)
target_compile_options(partition_test PRIVATE -Wno-missing-designated-field-initializers)
kaos_h1_control(partition_test overlap KAOS_PARTITION_FLAW_OVERLAP partition bad_entries
  "an entry on another's blocks is told"
  SOURCES ${storage_tests}/partition_test.cpp ${PART}/src/partition.cpp INCLUDES ${PART}/include)
target_compile_options(partition_test_flaw_overlap PRIVATE -Wno-missing-designated-field-initializers)
if(NOT KAOS_HOST_SANITIZE MATCHES "thread")
  kaos_fuzz(partition KAOS_PARTITION_FLAW_NO_BOUND "ERROR: AddressSanitizer|ERROR: libFuzzer: deadly signal|ERROR: libFuzzer: out-of-memory"
    SOURCES ${storage_tests}/partition_fuzz.cpp ${PART}/src/partition.cpp INCLUDES ${PART}/include)
endif()

# ---- The vfs's own volumes (LLD-06.2 §4.10, LLD-06.7) ----
set(VFS ${S}/system/servers/vfs)
kaos_add_ktest(bootfs_volume_test SOURCES ${storage_tests}/bootfs_volume_test.cpp ${VFS}/bootfs.cpp ${VFS}/tree.cpp
  LIBS kaos_fstest kaos_bootfs_writer LABELS h1)
kaos_h1_control(bootfs_volume_test dir-twice KAOS_BOOTFS_FLAW_DIR_TWICE bootfs_volume listing
  "a name is told twice"
  SOURCES ${storage_tests}/bootfs_volume_test.cpp ${VFS}/bootfs.cpp ${VFS}/tree.cpp ${KAOS_FSSERVER}
  INCLUDES ${fs_includes} ${S}/tests/libs/fstest ${S}/system/kits/support/headers ${S}/lib/bootfs/writer
  LIBS kaos_bootfs_writer kaos_query kaos_ring)
target_compile_options(bootfs_volume_test_flaw_dir-twice PRIVATE -Wno-missing-designated-field-initializers -Wno-four-char-constants)
kaos_h1_control(bootfs_volume_test tree-place KAOS_VFS_FLAW_TREE_PLACE tree_volume listing
  "a name is told twice"
  SOURCES ${storage_tests}/bootfs_volume_test.cpp ${VFS}/bootfs.cpp ${VFS}/tree.cpp ${KAOS_FSSERVER}
  INCLUDES ${fs_includes} ${S}/tests/libs/fstest ${S}/system/kits/support/headers ${S}/lib/bootfs/writer
  LIBS kaos_bootfs_writer kaos_query kaos_ring)
target_compile_options(bootfs_volume_test_flaw_tree-place PRIVATE -Wno-missing-designated-field-initializers -Wno-four-char-constants)
