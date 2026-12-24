# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# P2.devices' parts that need no kernel (LLD-05.1 to 05.3): tier H1.
set(DT ${S}/system/libs/drivertable)
set(drivertable_includes ${DT}/include ${S}/system/libs/devices/include
  ${S}/system/libs/servicetable/include ${S}/kernel/include)
set(drivertable_sources ${DT}/src/parse.cpp ${DT}/src/table.cpp)
add_library(kaos_drivertable STATIC ${drivertable_sources})
target_include_directories(kaos_drivertable PUBLIC ${drivertable_includes})
target_link_libraries(mkimage PRIVATE kaos_drivertable)

set(device_tests ${S}/tests/host/devices)
kaos_add_ktest(drivertable_test SOURCES ${device_tests}/drivertable_test.cpp LIBS kaos_drivertable LABELS h1)
kaos_h1_control(drivertable_test order KAOS_DRIVERTABLE_FLAW_ORDER drivertable round "FAIL .*matches are not in order"
  SOURCES ${device_tests}/drivertable_test.cpp ${drivertable_sources} INCLUDES ${drivertable_includes})
if(NOT KAOS_HOST_SANITIZE MATCHES "thread")
  kaos_fuzz(drivertable KAOS_DRIVERTABLE_FLAW_NO_END "ERROR: AddressSanitizer"
    SOURCES ${device_tests}/drivertable_fuzz.cpp ${drivertable_sources} INCLUDES ${drivertable_includes})
endif()

# The device graph.
set(DG ${S}/system/libs/devicegraph)
set(graph_includes ${DG}/include ${drivertable_includes} ${S}/system/libs/service/include ${S}/lib/fdt/include
  ${S}/system/runtime/startup/include)
add_library(kaos_devicegraph STATIC ${DG}/src/graph.cpp)
target_include_directories(kaos_devicegraph PUBLIC ${graph_includes})
target_link_libraries(kaos_devicegraph PUBLIC kaos_drivertable kaos_fdt)
kaos_add_ktest(graph_test SOURCES ${device_tests}/graph_test.cpp LIBS kaos_devicegraph LABELS h1)
target_compile_definitions(graph_test PRIVATE KAOS_SOURCE="${S}")
foreach(c IN ITEMS "last-match|LAST_MATCH|match|FAIL .*name" "any-provider|ANY_PROVIDER|order|FAIL .*before what it needs"
    "circle|CIRCLE|stuck|FAIL .*one@16" "pages|PAGES|pages|FAIL .*parts" "one-bus|ONE_BUS|reach|FAIL .*two")
  string(REPLACE "|" ";" c "${c}")
  list(GET c 0 name)
  list(GET c 1 flaw)
  list(GET c 2 case)
  list(GET c 3 says)
  kaos_h1_control(graph_test ${name} KAOS_GRAPH_FLAW_${flaw} graph ${case} "${says}"
    SOURCES ${device_tests}/graph_test.cpp ${DG}/src/graph.cpp INCLUDES ${graph_includes}
    LIBS kaos_drivertable kaos_fdt)
  target_compile_definitions(graph_test_flaw_${name} PRIVATE KAOS_SOURCE="${S}")
endforeach()
# The product's table, and for the control the one without its first driver.
include(${S}/system/drivers/product.cmake)
set(all_manifests ${KAOS_PRODUCT_MANIFESTS})
list(POP_FRONT KAOS_PRODUCT_MANIFESTS)
foreach(t IN ITEMS product product-less)
  set(manifests ${all_manifests})
  if(t STREQUAL product-less)
    set(manifests ${KAOS_PRODUCT_MANIFESTS})
  endif()
  add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/${t}.drivers
    COMMAND mkimage drivers --out ${CMAKE_BINARY_DIR}/${t}.drivers ${manifests}
    DEPENDS mkimage ${manifests} VERBATIM)
endforeach()
add_custom_target(product_tables DEPENDS ${CMAKE_BINARY_DIR}/product.drivers ${CMAKE_BINARY_DIR}/product-less.drivers)
kaos_add_ktest(tree_drivers_test SOURCES ${device_tests}/tree_test.cpp LIBS kaos_devicegraph LABELS h1)
target_compile_definitions(tree_drivers_test PRIVATE KAOS_SOURCE="${S}" KAOS_TABLE="${CMAKE_BINARY_DIR}/product.drivers")
kaos_h1_control(tree_drivers_test one-less KAOS_TREE_CONTROL drivertable tree "FAIL .*rtc@101000 has '', not goldfish_rtc"
  SOURCES ${device_tests}/tree_test.cpp ${DG}/src/graph.cpp INCLUDES ${graph_includes} LIBS kaos_drivertable kaos_fdt)
target_compile_definitions(tree_drivers_test_flaw_one-less PRIVATE KAOS_SOURCE="${S}"
  KAOS_TABLE="${CMAKE_BINARY_DIR}/product-less.drivers")
add_dependencies(tree_drivers_test product_tables)
add_dependencies(tree_drivers_test_flaw_one-less product_tables)
if(NOT KAOS_HOST_SANITIZE MATCHES "thread")
  kaos_fuzz(graph KAOS_GRAPH_FLAW_NO_BOUND "ERROR: AddressSanitizer|runtime error"
    SOURCES ${device_tests}/graph_fuzz.cpp ${DG}/src/graph.cpp ${drivertable_sources} ${S}/lib/fdt/src/fdt.cpp
    INCLUDES ${graph_includes} DEFINES KAOS_SOURCE="${S}" SEEDS ${S}/tests/data/dtb)
endif()

# ---- libdriver over models (LLD-05.2 §8). ----
set(DRV ${S}/system/libs/driver)
set(driver_includes ${DRV}/include ${S}/system/libs/devices/include)
add_library(kaos_driver_headers INTERFACE)
target_include_directories(kaos_driver_headers INTERFACE ${driver_includes})
kaos_add_ktest(driver_test SOURCES ${S}/tests/host/driver/driver_test.cpp
  LIBS kaos_core_host kaos_driver_headers LABELS h1)
foreach(c IN ITEMS "two-loads|TWO_LOADS|regs|one load and one store" "highest|HIGHEST|reach|FAIL "
    "no-flush|NO_FLUSH|cache|stale CPU read" "no-clean|NO_CLEAN|cache|has not cleaned"
    "inval|INVAL|cache|invalidate discarded" "no-flush-kernel|NO_FLUSH|cache_kernel|stale CPU read")
  string(REPLACE "|" ";" c "${c}")
  list(GET c 0 name)
  list(GET c 1 flaw)
  list(GET c 2 case)
  list(GET c 3 says)
  kaos_h1_control(driver_test ${name} KAOS_DRIVER_FLAW_${flaw} driver ${case} "${says}"
    SOURCES ${S}/tests/host/driver/driver_test.cpp INCLUDES ${driver_includes} LIBS kaos_core_host)
endforeach()
set(provider SOURCES ${S}/tests/host/driver/provider_test.cpp ${DRV}/src/provider_server.cpp)
kaos_add_ktest(provider_test ${provider} LIBS kaos_driver_headers kaos_abi LABELS h1)
kaos_h1_control(provider_test first-off KAOS_PROVIDER_FLAW_FIRST_OFF provider users "FAIL .*wrong"
  ${provider} INCLUDES ${driver_includes})
kaos_h1_control(provider_test reset-first KAOS_PROVIDER_FLAW_RESET_FIRST provider order "FAIL .*the order of a feed"
  ${provider} INCLUDES ${driver_includes})
kaos_h1_control(provider_test stale KAOS_DRIVER_FLAW_STALE clients badges "FAIL .*Gone"
  ${provider} INCLUDES ${driver_includes})
set(virtio SOURCES ${S}/tests/host/driver/virtio_test.cpp)
target_include_directories(kaos_driver_headers INTERFACE ${S}/system/libs/virtio/include)
kaos_add_ktest(virtio_test ${virtio} LIBS kaos_driver_headers kaos_abi kaos_dma_model LABELS h1)
kaos_h1_control(virtio_test index-first KAOS_VIRTIO_FLAW_INDEX_FIRST virtio queue "FAIL .*not whole"
  ${virtio} INCLUDES ${driver_includes} ${S}/system/libs/virtio/include LIBS kaos_dma_model)

# The block server's decisions (LLD-05.5 §8).
set(block SOURCES ${S}/tests/host/driver/block_test.cpp ${DRV}/src/block_core.cpp)
kaos_add_ktest(block_test ${block} LIBS kaos_driver_headers kaos_abi LABELS h1)
foreach(c IN ITEMS "overflow|OVERFLOW|checks|FAIL " "no-marks|NO_MARKS|pool|FAIL "
    "one-queue|ONE_QUEUE|fair|FAIL .*bytes before a read" "no-fua|NO_FUA|durable|FAIL .*not durable"
    "joins|JOINS|durable|FAIL .*not durable" "forgets|FORGETS|durable|FAIL .*not durable")
  string(REPLACE "|" ";" c "${c}")
  list(GET c 0 name)
  list(GET c 1 flaw)
  list(GET c 2 case)
  list(GET c 3 says)
  kaos_h1_control(block_test ${name} KAOS_BLOCK_FLAW_${flaw} block ${case} "${says}"
    ${block} INCLUDES ${driver_includes})
endforeach()

# The network server's (LLD-05.6 §8).
set(net SOURCES ${S}/tests/host/driver/net_test.cpp)
kaos_add_ktest(net_test ${net} LIBS kaos_driver_headers kaos_abi LABELS h1)
kaos_h1_control(net_test checksum KAOS_NET_FLAW_CHECKSUM net checksum "FAIL a checksum"
  ${net} INCLUDES ${driver_includes})
kaos_h1_control(net_test no-map KAOS_NET_FLAW_NO_MAP net map "FAIL a buffer taken twice"
  ${net} INCLUDES ${driver_includes})
