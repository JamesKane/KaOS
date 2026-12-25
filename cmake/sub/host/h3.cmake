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
target_include_directories(kaos_syshost PRIVATE ${S}/system/runtime/startup/include)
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
kaos_add_h3(h3_calls ALONE SOURCES ${S}/tests/h3/calls_test.cpp
  PROGRAMS waits addr addrpeer ipc ipcpeer statuses ring ringpeer deaths deathspeer pager pagepeer tree treepeer
  DEFINES # `deaths` has 10 ms to be told
    KAOS_ABI_TESTS="${S}/tests/abi" KAOS_MANIFESTS="${S}/tests/qemu/manifests")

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

# ---- `init` and its servers (LLD-03.2, LLD-03.3, LLD-03.7), from their own sources ----
include(${S}/system/servers/init/sources.cmake)
include(${S}/system/servers/sources.cmake)
kaos_host_program(init SOURCES ${KAOS_INIT_SOURCES} INCLUDES ${KAOS_INIT_INCLUDES}
  LIBS kaos_bootfs kaos_elf kaos_fdt)
foreach(s IN LISTS KAOS_SERVERS)
  kaos_host_server(${s} SOURCES ${KAOS_SERVER_${s}} ${KAOS_SERVICE_SOURCES}
    INCLUDES ${KAOS_SERVICE_INCLUDES} ${KAOS_FSCORE_INCLUDES} ${S}/lib/sync/include LIBS kaos_bootfs kaos_elf kaos_fdt)
endforeach()
# runtime_loader's: its page says that the program is in the startup block (LLD-12.2 §4.2).
add_custom_command(OUTPUT ${KAOS_HOST_STUBS}/runtime_loader
  COMMAND ${Python3_EXECUTABLE} ${S}/tools/mkhoststub @startup pie ${KAOS_HOST_STUBS}/runtime_loader
  DEPENDS ${S}/tools/mkhoststub VERBATIM)
add_custom_target(stub_runtime_loader DEPENDS ${KAOS_HOST_STUBS}/runtime_loader)
# A program of the tests' tables, whose arguments say what it does; it launches itself too.
set(P ${S}/tests/h3/programs)
set(L ${S}/system/libs)
set(service SOURCES ${P}/service.cpp ${P}/service_init.cpp ${P}/service_launch.cpp
    ${P}/service_servers.cpp ${L}/launch/src/launch.cpp ${L}/imageload/src/client.cpp
    ${L}/imageload/src/error_text.cpp ${L}/logclient/src/logclient.cpp
    ${L}/debugclient/src/debugclient.cpp ${P}/service_devices.cpp ${P}/service_virtio.cpp ${P}/service_generic.cpp ${P}/service_block.cpp ${P}/service_net.cpp
    ${L}/deviceclient/src/deviceclient.cpp ${L}/deviceclient/src/device.cpp ${L}/deviceclient/src/disk.cpp ${L}/deviceclient/src/network.cpp ${KAOS_SERVICE_SOURCES}
    ${P}/service_files.cpp ${S}/system/runtime/libroot/os/fd/paths.cpp ${L}/fs/src/session.cpp ${L}/fs/src/namespace.cpp ${KAOS_FSCORE} ${KAOS_FSCORE_KEYS} ${L}/fsserver/src/service.cpp
  INCLUDES ${KAOS_SERVICE_INCLUDES} ${KAOS_FSCORE_INCLUDES} ${L}/deviceclient/include ${S}/lib/sync/include
    ${L}/fs/include ${L}/fsserver/include ${S}/tests/libs/fstest ${S}/system/kits/support/headers ${L}/policy/include LIBS kaos_bootfs kaos_ring
  MANIFEST ${P}/service.manifest
  DEFINES KAOS_DIES=40)
kaos_host_server(service ${service})
kaos_host_server(service-undo ${service} KAOS_KCALL_HOOK)
kaos_host_server(debug_server-dies SOURCES ${KAOS_SERVER_debug_server} ${KAOS_SERVICE_SOURCES}
  INCLUDES ${KAOS_SERVICE_INCLUDES} ${KAOS_FSCORE_INCLUDES} ${S}/lib/sync/include LIBS kaos_bootfs kaos_elf
  DEFINES KAOS_DEBUG_TEST_DIES)
add_dependencies(prog_init stub_runtime_loader)
kaos_add_h3(h3_init SOURCES ${S}/tests/h3/init_test.cpp
  PROGRAMS init ${KAOS_SERVERS} service service-undo debug_server-dies
  DEFINES KAOS_HOST_STUBS="${KAOS_HOST_STUBS}")


# Its controls: a program built with a flaw takes the place of the right one.
foreach(c IN ITEMS
    "init|keep|KAOS_INIT_FLAW_KEEP|init|keep"
    "init|stand-in|KAOS_INIT_FLAW_NO_STAND_IN|init|stand_in"
    "init|authorities|KAOS_INIT_FLAW_AUTHORITIES|init|factory"
    "init|no-probe|KAOS_INIT_FLAW_NO_PROBE|init|power"
    "init|off-word|KAOS_INIT_FLAW_OFF_WORD|init|off_is_reset"
    "init|stop-order|KAOS_INIT_FLAW_STOP_ORDER|init|shutdown"
    "init|any-attempt|KAOS_INIT_FLAW_ANY_ATTEMPT|init|volume"
    "service|grant|KAOS_LAUNCH_FLAW_GRANT|launch|rights"
    "service|record|KAOS_LAUNCH_FLAW_RECORD|launch|rights"
    "service|seed|KAOS_LAUNCH_FLAW_SEED|launch|random"
    "service|seal|KAOS_LAUNCH_FLAW_SEAL|launch|sealed"
    "init|count|KAOS_INIT_FLAW_COUNT_LOST|init|safe"
    "service|no-unmap|KAOS_LAUNCH_FLAW_NO_UNMAP KAOS_KCALL_HOOK|launch|undo"
    "loader|digest|KAOS_LOADER_FLAW_DIGEST|servers|damaged"
    "loader|length|KAOS_LOADER_FLAW_LENGTH|servers|loader"
    "syslog_daemon|no-proof|KAOS_LOG_FLAW_NO_PROOF|servers|log"
    "syslog_daemon|read|KAOS_LOG_FLAW_READ|servers|log"
    "debug_server|gone|KAOS_DEBUG_FLAW_GONE|servers|debug")
  string(REPLACE "|" ";" c "${c}")
  list(GET c 0 name)
  list(GET c 1 what)
  list(GET c 2 defines)
  list(GET c 3 suite)
  list(GET c 4 case)
  string(REPLACE " " ";" defines "${defines}")
  if(name STREQUAL "init")
    kaos_host_program(init-${what} SOURCES ${KAOS_INIT_SOURCES} INCLUDES ${KAOS_INIT_INCLUDES}
      LIBS kaos_bootfs kaos_elf kaos_fdt DEFINES ${defines})
  elseif(name STREQUAL "service")
    kaos_host_server(service-${what} ${service} ${defines})
  else()
    kaos_host_server(${name}-${what} SOURCES ${KAOS_SERVER_${name}} ${KAOS_SERVICE_SOURCES}
      INCLUDES ${KAOS_SERVICE_INCLUDES} ${KAOS_FSCORE_INCLUDES} ${S}/lib/sync/include LIBS kaos_bootfs kaos_elf
      DEFINES ${defines})
  endif()
  add_dependencies(h3_init prog_${name}-${what})
  kaos_h3_control(h3_init ${what} ${suite} ${case} "FAIL |no end after")
endforeach()

# ---- The device_manager and libdriver (LLD-05.1, LLD-05.2) ----
set(fake SOURCES ${P}/fake.cpp ${L}/driver/src/device.cpp ${L}/driver/src/loop.cpp
    ${L}/driver/src/provider_server.cpp ${L}/driver/src/generic_server.cpp ${L}/driver/src/sys_platform.cpp
    ${L}/logclient/src/logclient.cpp ${KAOS_SERVICE_SOURCES}
  INCLUDES ${KAOS_SERVICE_INCLUDES} ${L}/driver/include ${S}/lib/sync/include
  LIBS kaos_bootfs kaos_fdt DEFINES KAOS_KCALL_HOOK)
kaos_host_server(fake ${fake})
set(uart16550 ${fake})
list(TRANSFORM uart16550 REPLACE "^${P}/fake.cpp$" "${S}/system/drivers/uart16550/uart16550.cpp")
list(REMOVE_ITEM uart16550 KAOS_KCALL_HOOK) # the last: what follows DEFINES
kaos_host_server(uart16550 ${uart16550})
set(virtio_block ${uart16550})
list(TRANSFORM virtio_block REPLACE "^.*/uart16550.cpp$" "${S}/system/drivers/virtio_block/virtio_block.cpp")
list(TRANSFORM virtio_block REPLACE "^kaos_fdt$" "kaos_fdt;kaos_ring")
list(INSERT virtio_block 1 ${L}/driver/src/block_server.cpp ${L}/driver/src/block_core.cpp)
list(FIND virtio_block INCLUDES at)
math(EXPR at "${at} + 1")
list(INSERT virtio_block ${at} ${L}/virtio/include)
kaos_host_server(virtio_block ${virtio_block})
set(virtio_net ${virtio_block})
list(TRANSFORM virtio_net REPLACE "virtio_block/virtio_block.cpp$" "virtio_net/virtio_net.cpp")
list(TRANSFORM virtio_net REPLACE "block_server.cpp$" "network_server.cpp")
list(TRANSFORM virtio_net REPLACE "block_core.cpp$" "line_thread.cpp")
kaos_host_server(virtio_net ${virtio_net})
kaos_host_server(virtio_net-dies ${virtio_net} KAOS_KCALL_HOOK KAOS_DIES=40 KAOS_DIES_CALLS=1 KAOS_DIES_LATE_S=40)
target_sources(prog_virtio_net-dies PRIVATE ${P}/dies.cpp)
# The door to the host's files is for the programs of tests/fakes, and those alone (LLD-12.2 §4.9).
add_library(kaos_host_io STATIC ${H}/host_io.cpp)
target_link_libraries(kaos_host_io PRIVATE kaos_syshost_rt)
set(fake_block ${virtio_block})
list(TRANSFORM fake_block REPLACE "^.*/virtio_block.cpp$" "${S}/tests/fakes/fake_block/fake_block.cpp")
list(TRANSFORM fake_block REPLACE "^kaos_ring$" "kaos_ring;kaos_host_io")
kaos_host_server(fake_block ${fake_block})
kaos_host_server(virtio_block-lies ${virtio_block} KAOS_BLOCK_TEST_LIES)
set(dies ${virtio_block})
list(INSERT dies 1 ${P}/dies.cpp)
kaos_host_server(virtio_block-dies ${dies} KAOS_KCALL_HOOK KAOS_DIES=40 KAOS_DIES_CALLS=1 KAOS_DIES_LATE_S=40)
kaos_add_h3(h3_devices SOURCES ${S}/tests/h3/devices_test.cpp ${L}/drivertable/src/table.cpp
    ${L}/drivertable/src/parse.cpp
  PROGRAMS init ${KAOS_SERVERS} service fake uart16550 virtio_block virtio_block-lies virtio_block-dies virtio_net virtio_net-dies fake_block
  DEFINES KAOS_HOST_STUBS="${KAOS_HOST_STUBS}")
target_include_directories(h3_devices PRIVATE ${L}/servicetable/include ${L}/devices/include ${L}/drivertable/include
  ${S}/tests/host ${KAOS_SERVICE_INCLUDES})
foreach(c IN ITEMS
    "device_manager|no-count|KAOS_DEVICES_FLAW_NO_COUNT|manager|restart"
    "device_manager|gone-not-ready|KAOS_DEVICES_FLAW_GONE_NOT_READY|manager|restart"
    "device_manager|no-feed|KAOS_DEVICES_FLAW_NO_FEED|manager|refeed"
    "device_manager|kills-called|KAOS_DEVICES_FLAW_KILLS_CALLED|manager|hang_below"
    "device_manager|no-ready-max|KAOS_DEVICES_FLAW_NO_READY_MAX|manager|ready"
    "device_manager|classes|KAOS_DEVICES_FLAW_CLASSES|manager|classes"
    "device_manager|no-adopt|KAOS_DEVICES_FLAW_NO_ADOPT|manager|adopt"
    "device_manager|names|KAOS_DEVICES_FLAW_NAMES|manager|names"
    "device_manager|stop-all|KAOS_DEVICES_FLAW_STOP_ALL|manager|stop"
    "fake|waits|KAOS_DRIVER_FLAW_WAITS|manager|slow_provider"
    "fake|stale|KAOS_DRIVER_FLAW_STALE|manager|stale"
    "fake|access|KAOS_DRIVER_FLAW_ACCESS|manager|badge"
    "fake|cached-ring|KAOS_DRIVER_FLAW_CACHED_RING|driver|shared"
    "fake|no-stop|KAOS_DRIVER_FLAW_NO_STOP|driver|life"
    "fake|proved-anyway|KAOS_DRIVER_FLAW_PROVED_ANYWAY|driver|quiet"
    "fake|no-second-try|KAOS_DRIVER_FLAW_NO_SECOND_TRY|driver|peer"
    "fake|events-lost|KAOS_DRIVER_FLAW_EVENTS_LOST|provider|events"
    "fake|no-arm|KAOS_GENERIC_FLAW_NO_ARM|device|stream"
    "fake|no-cut|KAOS_GENERIC_FLAW_NO_CUT|device|sized"
    "fake|length|KAOS_GENERIC_FLAW_LENGTH|device|fuzz"
    "fake|no-copy|KAOS_GENERIC_FLAW_NO_COPY|device|region"
    "fake|open-region|KAOS_DRIVER_FLAW_ACCESS|device|calls"
    "virtio_block|range|KAOS_BLOCK_FLAW_RANGE|block|calls"
    "virtio_block|overflow|KAOS_BLOCK_FLAW_OVERFLOW|block|hostile"
    "fake_block|no-flush|KAOS_FAKE_FLAW_NO_FLUSH|block|durable"
    "fake_block|no-fua|KAOS_BLOCK_FLAW_NO_FUA|block|durable"
    "virtio_net|no-map|KAOS_NET_FLAW_NO_MAP|net|owner"
    "virtio_net|dry|KAOS_NET_FLAW_DRY|net|dry"
    "service|any-tag|KAOS_DISK_FLAW_ANY_TAG|block|liar"
    "service|not-again|KAOS_TEST_FLAW_NOT_AGAIN|block|death"
    "uart16550|any-rate|KAOS_UART_FLAW_ANY_RATE|serial|pc"
    "uart16550|no-unit|KAOS_UART_FLAW_NO_UNIT|serial|k1"
    "uart16550|readers|KAOS_UART_FLAW_READERS|serial|one_reader")
  string(REPLACE "|" ";" c "${c}")
  list(GET c 0 name)
  list(GET c 1 what)
  list(GET c 2 define)
  list(GET c 3 suite)
  list(GET c 4 case)
  if(name MATCHES "^(fake|uart16550|virtio_block|virtio_net|fake_block|service)$")
    kaos_host_server(${name}-${what} ${${name}} ${define})
  else()
    kaos_host_server(${name}-${what} SOURCES ${KAOS_SERVER_${name}} ${KAOS_SERVICE_SOURCES}
      INCLUDES ${KAOS_SERVICE_INCLUDES} ${KAOS_FSCORE_INCLUDES} ${S}/lib/sync/include LIBS kaos_bootfs kaos_elf kaos_fdt
      DEFINES ${define})
  endif()
  add_dependencies(h3_devices prog_${name}-${what})
  kaos_h3_control(h3_devices ${what} ${suite} ${case} "FAIL |no end after|the host refuses a mapping")
endforeach()

# ---- The file protocol between teams, and the vfs (LLD-06.2, LLD-06.7) ----
# A file system in memory, which the images of these tests have where KFS's server belongs. The
# host kernel starts a team's program by its name, so here it has that name too.
kaos_host_server(kfs SOURCES ${P}/memfs.cpp ${KAOS_FSCORE} ${KAOS_FSCORE_KEYS}
    ${L}/fsserver/src/service.cpp ${L}/deviceclient/src/disk.cpp ${KAOS_SERVICE_SOURCES}
  INCLUDES ${KAOS_SERVICE_INCLUDES} ${KAOS_FSCORE_INCLUDES} ${S}/lib/sync/include ${S}/tests/libs/fstest
    ${S}/system/kits/support/headers LIBS kaos_bootfs kaos_ring)
# KFS's own server, at a path of its own: the vfs is told where with `kfs=`. The tests' build
# takes orders (a walk to `die!`) and has a small cache.
set(kfs_real SOURCES ${KAOS_SERVER_kfs} ${KAOS_SERVICE_SOURCES}
  INCLUDES ${KAOS_SERVICE_INCLUDES} ${KAOS_KFS_INCLUDES} ${S}/lib/sync/include LIBS kaos_bootfs kaos_ring)
kaos_host_server(kfs-real ${kfs_real} DEFINES KAOS_KFS_TEST_ORDERS)
# The Storage Kit: libbe's sources over the tests' Kernel Kit, in a service of `init`.
set(storagekit SOURCES ${P}/storage_kit.cpp ${P}/kernel_kit.cpp ${S}/system/tools/hey/parse.cpp
    ${S}/system/tools/hey/ref.cpp ${KAOS_BE_MESSAGE_SOURCES} ${KAOS_BE_SUPPORT_SOURCES}
    ${KAOS_BE_LOOPER_SOURCES} ${KAOS_BE_TRANSPORT_SOURCES} ${KAOS_BE_STORAGE_SOURCES}
    ${S}/system/kits/app/message/handles.cpp ${KAOS_SERVICE_SOURCES}
  INCLUDES ${KAOS_KIT_HEADERS} ${KAOS_BE_STORAGE_INCLUDES} ${KAOS_SERVICE_INCLUDES} LIBS kaos_bootfs kaos_ring
  DEFINES KAOS_KIT_IN_SERVICE)
kaos_host_server(storagekit ${storagekit})
# The registrar (LLD-03.4), and a client of it.
set(R ${S}/system/servers/registrar)
set(kit_sources ${P}/kernel_kit.cpp ${KAOS_BE_MESSAGE_SOURCES} ${KAOS_BE_SUPPORT_SOURCES}
    ${KAOS_BE_LOOPER_SOURCES} ${KAOS_BE_TRANSPORT_SOURCES} ${S}/system/kits/app/message/handles.cpp
    ${KAOS_SERVICE_SOURCES} ${L}/lookup/src/lookup.cpp
    ${L}/fs/src/namespace.cpp ${L}/fs/src/session.cpp ${L}/logclient/src/logclient.cpp)
set(registrar_includes ${KAOS_KIT_HEADERS} ${S}/lib/sync/include ${S}/system/kits/app/transport ${S}/system/kits/app/private
    ${L}/policy/include ${L}/lookup/include ${L}/servicetable/include ${L}/sniff/include ${KAOS_SERVICE_INCLUDES} ${P})
set(registrar SOURCES ${R}/main.cpp ${R}/lookup.cpp ${R}/desk.cpp ${R}/files.cpp ${R}/launch.cpp ${R}/lookups.cpp
    ${R}/jobs.cpp ${R}/mime.cpp ${R}/mimedesk.cpp ${R}/mounts.cpp ${R}/papers.cpp ${R}/programs.cpp ${R}/recent.cpp ${R}/requests.cpp ${R}/roster.cpp ${R}/shutdown.cpp ${R}/starter.cpp ${L}/launch/src/launch.cpp
    ${L}/servicetable/src/servicetable.cpp ${L}/sniff/src/sniff.cpp
    ${L}/policy/src/policy.cpp ${L}/debugclient/src/debugclient.cpp ${L}/imageload/src/client.cpp ${L}/imageload/src/error_text.cpp
    ${kit_sources}
  INCLUDES ${registrar_includes} LIBS kaos_bootfs kaos_ring DEFINES KAOS_KIT_IN_SERVICE)
kaos_host_server(registrar ${registrar} KAOS_REGISTRAR_TEST_ORDERS)
kaos_host_server(asker SOURCES ${P}/asker.cpp ${kit_sources} INCLUDES ${registrar_includes}
  LIBS kaos_bootfs kaos_ring DEFINES KAOS_KIT_IN_SERVICE)
kaos_add_h3(h3_registrar SOURCES ${S}/tests/h3/registrar_test.cpp
  PROGRAMS init ${KAOS_SERVERS} service registrar asker
  DEFINES KAOS_HOST_STUBS="${KAOS_HOST_STUBS}")
foreach(c IN ITEMS "one-worker|ONE_WORKER|hanging" "old-badge|OLD_BADGE|renewed")
  string(REPLACE "|" ";" c "${c}")
  list(POP_FRONT c name flaw case)
  kaos_host_server(registrar-${name} ${registrar} KAOS_REGISTRAR_FLAW_${flaw})
  add_dependencies(h3_registrar prog_registrar-${name})
  kaos_h3_control(h3_registrar ${name} reg ${case} "asker: FAIL ")
endforeach()
# It starts programs from a volume: app.cpp, as files with different manifests.
foreach(p IN ITEMS app launcher)
  set(sources ${kit_sources})
  if(p STREQUAL "launcher")
    list(APPEND sources ${R}/files.cpp)
  else()
    list(REMOVE_ITEM sources ${L}/service/src/service.cpp)
  endif()
  list(APPEND sources ${P}/launch_facts.cpp ${P}/storage_hooks.cpp ${KAOS_BE_ROSTER_SOURCES} ${KAOS_BE_STORAGE_SOURCES})
  list(REMOVE_DUPLICATES sources)
  kaos_host_server(${p} SOURCES ${P}/${p}.cpp ${sources} INCLUDES ${registrar_includes} ${KAOS_BE_ROSTER_INCLUDES}
    LIBS kaos_bootfs kaos_ring DEFINES KAOS_KIT_IN_SERVICE)
endforeach()
foreach(p IN ITEMS serves dies)
  kaos_host_stub(service-${p} launcher ${S}/tests/data/policy/service-${p}.manifest)
endforeach()
foreach(p IN ITEMS single many exclusive home tool)
  kaos_host_stub(app-${p} app ${S}/tests/data/policy/app-${p}.manifest)
endforeach()
set(storagekit_controls "")
foreach(c IN ITEMS "one-page|ONE_PAGE" "all-rights|ALL_RIGHTS" "no-bound|NO_BOUND" "stop-late|STOP_LATE"
    "no-rewatch|NO_REWATCH" "type-counts|TYPE_COUNTS")
  string(REPLACE "|" ";" c "${c}")
  list(GET c 0 name)
  list(GET c 1 define)
  kaos_host_server(storagekit-${name} ${storagekit} KAOS_STORAGE_FLAW_${define})
  list(APPEND storagekit_controls storagekit-${name})
endforeach()
kaos_host_server(kfs-real-forget ${kfs_real} DEFINES KAOS_KFS_TEST_ORDERS KAOS_KFS_FLAW_FORGET)
kaos_host_server(kfs-real-wait-here ${kfs_real} DEFINES KAOS_KFS_TEST_ORDERS KAOS_KFS_FLAW_WAIT_HERE)
kaos_host_server(kfs-real-trust-kernel ${kfs_real} DEFINES KAOS_KFS_TEST_ORDERS KAOS_CACHE_FLAW_TRUST_KERNEL)
kaos_add_h3(h3_kfs SOURCES ${S}/tests/h3/kfs_test.cpp ${L}/drivertable/src/table.cpp
    ${L}/drivertable/src/parse.cpp ${L}/partition/src/partition.cpp
  PROGRAMS init ${KAOS_SERVERS} service fake fake_block virtio_block kfs-real kfs-real-forget kfs-real-wait-here kfs-real-trust-kernel vfs-any-root storagekit
    ${storagekit_controls}
  LIBS kaos_blocksim
  DEFINES KAOS_HOST_STUBS="${KAOS_HOST_STUBS}")
target_include_directories(h3_kfs PRIVATE ${L}/servicetable/include ${L}/devices/include ${L}/drivertable/include
  ${S}/tests/host ${S}/tests/host/storage ${L}/partition/include ${KAOS_SERVICE_INCLUDES})
add_dependencies(h3_kfs stub_runtime_loader)
kaos_add_h3(h3_launch SOURCES ${S}/tests/h3/launch_test.cpp ${L}/drivertable/src/table.cpp
    ${L}/drivertable/src/parse.cpp ${L}/partition/src/partition.cpp
  PROGRAMS init ${KAOS_SERVERS} service fake virtio_block kfs-real registrar app launcher LIBS kaos_blocksim
  DEFINES KAOS_HOST_STUBS="${KAOS_HOST_STUBS}")
target_include_directories(h3_launch PRIVATE ${L}/servicetable/include ${L}/devices/include ${L}/drivertable/include
  ${S}/tests/host ${S}/tests/host/storage ${L}/partition/include ${KAOS_SERVICE_INCLUDES})
add_dependencies(h3_launch stub_runtime_loader)
foreach(c IN ITEMS "own-exe|OWN_EXE|own_exe" "wide-mount|WIDE_MOUNT|names" "no-entry|NO_ENTRY|single"
    "service-mounts|SERVICE_MOUNTS|services" "all-types|ALL_TYPES|mime" "ref-ids|REF_IDS|papers"
    "any-policy|ANY_POLICY|papers" "no-wait|NO_WAIT|shutdown")
  string(REPLACE "|" ";" c "${c}")
  list(POP_FRONT c name flaw case)
  kaos_host_server(registrar-${name} ${registrar} KAOS_REGISTRAR_TEST_ORDERS KAOS_REGISTRAR_FLAW_${flaw})
  add_dependencies(h3_launch prog_registrar-${name})
  kaos_h3_control(h3_launch ${name} launch ${case} "launcher: FAIL ")
endforeach()
kaos_h3_control(h3_kfs trust-kernel kfs pressure "FAIL |no end after")
foreach(c IN ITEMS "one-page|storage_kit|FAIL |no end after|ended by itself"
    "all-rights|storage_kit|FAIL line [0-9]+: reader.IsReadable"
    "no-bound|storage_kit|FAIL line [0-9]+: slow.MessageQueue"
    "stop-late|storage_kit|FAIL line [0-9]+: catcher.quiet"
    "type-counts|storage_kit|FAIL line [0-9]+: report.lossy == 2"
    "no-rewatch|storage_kit_restart|FAIL line [0-9]+: no message came")
  string(REPLACE "|" ";" c "${c}")
  list(GET c 0 name)
  list(GET c 1 case)
  list(REMOVE_AT c 0 1)
  list(JOIN c "|" regex)
  kaos_h3_control(h3_kfs ${name} kfs ${case} "${regex}")
endforeach()
kaos_host_server(vfs-any-root SOURCES ${KAOS_SERVER_vfs} ${KAOS_SERVICE_SOURCES}
  INCLUDES ${KAOS_SERVICE_INCLUDES} ${KAOS_FSCORE_INCLUDES} ${S}/lib/sync/include LIBS kaos_bootfs kaos_elf kaos_fdt
  DEFINES KAOS_VFS_FLAW_ANY_ROOT)
kaos_host_server(vfs-any-order SOURCES ${KAOS_SERVER_vfs} ${KAOS_SERVICE_SOURCES}
  INCLUDES ${KAOS_SERVICE_INCLUDES} ${KAOS_FSCORE_INCLUDES} ${S}/lib/sync/include LIBS kaos_bootfs kaos_elf kaos_fdt
  DEFINES KAOS_VFS_FLAW_ROOT_ORDER)
add_dependencies(h3_kfs prog_vfs-any-order)
kaos_h3_control(h3_kfs forget kfs driver_death "FAIL ")
kaos_h3_control(h3_kfs wait-here kfs stall "FAIL line [0-9]+: slow <= 1")
kaos_h3_control(h3_kfs any-order kfs root_order "FAIL line [0-9]+: text_of")
kaos_host_server(vfs-orders SOURCES ${KAOS_SERVER_vfs} ${KAOS_SERVICE_SOURCES}
  INCLUDES ${KAOS_SERVICE_INCLUDES} ${KAOS_FSCORE_INCLUDES} ${S}/lib/sync/include LIBS kaos_bootfs kaos_elf kaos_fdt
  DEFINES KAOS_VFS_TEST_ORDERS)
add_dependencies(h3_kfs prog_vfs-orders)
kaos_h3_control(h3_kfs any-root kfs root_never "FAIL |no end after")
# `launch.swap`: a launcher that loads the executable again at the start.
kaos_host_server(service-again ${service} KAOS_LAUNCH_FLAW_AGAIN)
add_dependencies(h3_kfs prog_service-again)
kaos_h3_control(h3_kfs again kfs launch_swap "FAIL line [0-9]+: is == end.1.")
# The log and the crash reports as files (LLD-03.7 §8). `orders`: a line `die!` ends the daemon.
foreach(c IN ITEMS "syslog_daemon|orders|KAOS_LOG_TEST_ORDERS|" "syslog_daemon|trust|KAOS_LOG_TEST_ORDERS;KAOS_LOG_FLAW_TRUST|log_restart"
    "syslog_daemon|no-stamp|KAOS_LOG_TEST_ORDERS;KAOS_LOG_FLAW_NO_STAMP|log_restart"
    "syslog_daemon|waits|KAOS_LOG_FLAW_WAITS|log_block" "debug_server|report-first|KAOS_DEBUG_FLAW_REPORT_FIRST|crash_hang")
  string(REGEX MATCH "^([^|]*)[|]([^|]*)[|]([^|]*)[|](.*)$" c "${c}")
  set(name ${CMAKE_MATCH_1}-${CMAKE_MATCH_2})
  set(what ${CMAKE_MATCH_2})
  set(case ${CMAKE_MATCH_4})
  kaos_host_server(${name} SOURCES ${KAOS_SERVER_${CMAKE_MATCH_1}} ${KAOS_SERVICE_SOURCES}
    INCLUDES ${KAOS_SERVICE_INCLUDES} ${KAOS_FSCORE_INCLUDES} ${S}/lib/sync/include LIBS kaos_bootfs kaos_elf
    DEFINES ${CMAKE_MATCH_3})
  add_dependencies(h3_kfs prog_${name})
  if(case)
    kaos_h3_control(h3_kfs ${what} kfs ${case} "FAIL |no end after")
  endif()
endforeach()
kaos_add_h3(h3_files SOURCES ${S}/tests/h3/files_test.cpp ${L}/drivertable/src/table.cpp
    ${L}/drivertable/src/parse.cpp ${L}/partition/src/partition.cpp
  PROGRAMS init ${KAOS_SERVERS} service fake virtio_block kfs
  DEFINES KAOS_HOST_STUBS="${KAOS_HOST_STUBS}")
target_include_directories(h3_files PRIVATE ${L}/servicetable/include ${L}/devices/include ${L}/drivertable/include
  ${S}/tests/host ${S}/tests/host/storage ${L}/partition/include ${KAOS_SERVICE_INCLUDES})
kaos_host_server(service-slot-twice ${service} KAOS_FS_FLAW_SLOT_TWICE)
add_dependencies(h3_files prog_service-slot-twice stub_runtime_loader)
kaos_host_server(service-up-stays ${service} KAOS_FS_FLAW_UP_STAYS)
add_dependencies(h3_files prog_service-up-stays)
kaos_host_server(service-one-pair ${service} KAOS_FS_FLAW_ONE_PAIR)
add_dependencies(h3_files prog_service-one-pair)
kaos_h3_control(h3_files one-pair fs rings "FAIL |no end after")
kaos_h3_control(h3_files up-stays vfs paths "FAIL |no end after")
# A writer on the server's core never meets it, and the host places the two.
set(often ${Python3_EXECUTABLE} ${S}/tools/check/often 10 "FAIL |no end after|the server ended")
kaos_h3_control(h3_files slot-twice fs rubbish "often: caught" OFTEN ${often})
foreach(c IN ITEMS "dir-twice|KAOS_BOOTFS_FLAW_DIR_TWICE|files" "device-rights|KAOS_VFS_FLAW_DEVICE_RIGHTS|dev"
    "no-probe|KAOS_VFS_FLAW_NO_PROBE|hang")
  string(REPLACE "|" ";" c "${c}")
  list(GET c 0 name)
  list(GET c 1 define)
  list(GET c 2 case)
  kaos_host_server(vfs-${name} SOURCES ${KAOS_SERVER_vfs} ${KAOS_SERVICE_SOURCES}
    INCLUDES ${KAOS_SERVICE_INCLUDES} ${KAOS_FSCORE_INCLUDES} ${S}/lib/sync/include LIBS kaos_bootfs kaos_elf kaos_fdt
    DEFINES ${define})
  add_dependencies(h3_files prog_vfs-${name})
  kaos_h3_control(h3_files ${name} vfs ${case} "FAIL |no end after")
endforeach()

# The loader's part with volumes (LLD-03.3 §8).
foreach(c IN ITEMS "one-thread|ONE_THREAD|h3_files|vfs|loader_hang|FAIL |no end after"
    "calls-client|CALLS_CLIENT|h3_kfs|kfs|loader|FAIL .*calls_to_fake"
    "exe-unused|EXE_UNUSED|h3_kfs|kfs|loader|FAIL .*e == 0")
  string(REPLACE "|" ";" c "${c}")
  list(GET c 0 name)
  list(GET c 1 define)
  list(GET c 2 test)
  list(GET c 3 suite)
  list(GET c 4 case)
  list(REMOVE_AT c 0 1 2 3 4)
  list(JOIN c "|" says)
  kaos_host_server(loader-${name} SOURCES ${KAOS_SERVER_loader} ${KAOS_SERVICE_SOURCES}
    INCLUDES ${KAOS_SERVICE_INCLUDES} ${KAOS_FSCORE_INCLUDES} ${S}/lib/sync/include LIBS kaos_bootfs kaos_elf
    DEFINES KAOS_LOADER_FLAW_${define})
  add_dependencies(${test} prog_loader-${name})
  kaos_h3_control(${test} ${name} ${suite} ${case} "${says}")
endforeach()

# ---- libbe between teams (LLD-04.2): its sources over a small Kernel Kit ----
set(messages SOURCES ${P}/messages.cpp ${P}/kernel_kit.cpp ${KAOS_BE_MESSAGE_SOURCES} ${KAOS_BE_SUPPORT_SOURCES}
    ${KAOS_BE_LOOPER_SOURCES} ${KAOS_BE_TRANSPORT_SOURCES} ${S}/system/kits/app/message/handles.cpp
  INCLUDES ${KAOS_KIT_HEADERS} ${S}/lib/sync/include LIBS kaos_ring DEFINES KAOS_BE_COUNTS=1 KAOS_BE_DEBUG=1)
kaos_host_program(messages ${messages})
kaos_host_program(messages-soft ${messages} KAOS_BE_SOURCES_SOFT=1)
kaos_add_h3(h3_messages SOURCES ${S}/tests/h3/messages_test.cpp PROGRAMS messages messages-soft)
foreach(c IN ITEMS
    "no_probe|conn|order|a message overtook another"
    "cold_past_lock|conn|order_contended|a message overtook another"
    "drop_at_gone|conn|last_words|last words were lost"
    "route_unheld|conn|last_words|last words were lost"
    "unbounded|conn|hung_peer|no end after"
    "answers_deposited|conn|hostile_asker|raw.tail - raw.head|who asks holds the looper up"
    "checked_first|conn|fuzz_sender|ended by itself|heap-buffer-overflow"
    "any_handles|conn|caps|a team's table can be filled by others"
    "any_bytes|conn|capacity|the queue has more than its capacity"
    "token_trusted|grant|all|the message chose its handler"
    "keys_allowed|grant|all|a command by a return address"
    "badge_kept|grant|all|grants are left"
    "script_always|script|allowed|lets more through than it was given")
  string(REPLACE "|" ";" c "${c}")
  list(POP_FRONT c name suite case)
  list(JOIN c "|" regex)
  set(define KAOS_BE_FLAW_TRANSPORT=${name})
  if(name STREQUAL "script_always")
    set(define KAOS_BE_FLAW_LOOPER=${name})
  endif()
  if(name STREQUAL "any_bytes")
    set(define KAOS_BE_FLAW_ANY_BYTES)
  endif()
  kaos_host_program(messages-${name} ${messages} ${define})
  add_dependencies(h3_messages prog_messages-${name})
  kaos_h3_control(h3_messages ${name} ${suite} ${case} "${regex}")
endforeach()

# ---- What KaOS code may take from the host (§4.6) ----
get_property(programs GLOBAL PROPERTY KAOS_HOST_PROGRAM_LIST)
set(objects "")
set(kit_objects "") # of programs with libbe, which has libroot under it on KaOS
foreach(p IN LISTS programs)
  if(p MATCHES "^prog_(messages|storagekit|registrar|asker|app|launcher)")
    list(APPEND kit_objects $<TARGET_OBJECTS:${p}>)
  else()
    list(APPEND objects $<TARGET_OBJECTS:${p}>)
  endif()
endforeach()
add_test(NAME check_host_symbols COMMAND ${Python3_EXECUTABLE} ${S}/tools/check/check-host-symbols
  --nm ${CMAKE_NM} --allow mallopt ${objects} $<TARGET_OBJECTS:p1_host>
  $<TARGET_OBJECTS:kaos_bootfs> $<TARGET_OBJECTS:kaos_elf> $<TARGET_OBJECTS:kaos_fdt>
  COMMAND_EXPAND_LISTS)
set(from_libroot "")
foreach(f IN ITEMS mallopt strlcpy dlsym printf puts putchar vasprintf strtoul __isoc23_strtoul wmemchr __errno_location __dynamic_cast
    __ctype_b_loc __ctype_tolower_loc mktime localtime_r)
  list(APPEND from_libroot --allow ${f})
endforeach()
add_test(NAME check_host_symbols.kits COMMAND ${Python3_EXECUTABLE} ${S}/tools/check/check-host-symbols
  --nm ${CMAKE_NM} ${from_libroot} ${kit_objects} COMMAND_EXPAND_LISTS)
set_tests_properties(check_host_symbols.kits PROPERTIES LABELS h3)
# Its control: a test's own object, which has threads and files.
add_test(NAME check_host_symbols.control COMMAND ${Python3_EXECUTABLE}
  ${S}/tools/check/check-host-symbols --nm ${CMAKE_NM} $<TARGET_OBJECTS:h3_port> COMMAND_EXPAND_LISTS)
set_tests_properties(check_host_symbols PROPERTIES LABELS h3)
set_tests_properties(check_host_symbols.control PROPERTIES LABELS h3
  PASS_REGULAR_EXPRESSION "symbol\\(s\\) that KaOS code may not have")

add_executable(host_run ${S}/tools/host_run/main.cpp)
target_link_libraries(host_run PRIVATE kaos_syshost)
