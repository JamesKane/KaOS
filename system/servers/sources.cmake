# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# What the system's servers with a libroot are made of, on KaOS and on a host. Without lib/, which
# the sub-builds have in their own ways.
set(L ${KAOS_SRC}/system/libs)
set(KAOS_SERVICE_SOURCES ${L}/service/src/service.cpp ${KAOS_SRC}/system/runtime/startup/src/startup.cpp)
set(KAOS_SERVICE_INCLUDES ${L}/crash/include ${L}/debugclient/include ${L}/devicegraph/include
  ${L}/devices/include ${L}/drivertable/include ${L}/launch/include ${L}/imageload/include
  ${L}/logclient/include ${L}/service/include ${KAOS_SRC}/system/runtime/startup/include
  ${L}/deviceclient/include ${L}/fs/include ${L}/fsserver/include ${KAOS_SRC}/lib/ring/include
  ${L}/partition/include)
set(M ${KAOS_SRC}/system/servers/device_manager)
set(KAOS_SERVERS loader syslog_daemon debug_server device_manager vfs)
set(KAOS_SERVER_device_manager ${M}/main.cpp ${M}/jobs.cpp ${M}/nodes.cpp
  ${L}/devicegraph/src/graph.cpp ${L}/drivertable/src/table.cpp ${L}/launch/src/launch.cpp
  ${L}/imageload/src/client.cpp ${L}/imageload/src/error_text.cpp ${L}/logclient/src/logclient.cpp
  ${L}/debugclient/src/debugclient.cpp)
set(O ${KAOS_SRC}/system/servers/loader)
set(KAOS_SERVER_loader ${O}/loader.cpp ${O}/cache.cpp ${O}/image.cpp ${O}/volumes.cpp
  ${L}/fs/src/session.cpp ${L}/imageload/src/boot.cpp ${L}/imageload/src/reply.cpp ${L}/imageload/src/error_text.cpp)
# A server of `init`'s with files on the system's volume.
set(KAOS_FOLDER ${L}/fs/src/folder.cpp ${L}/fs/src/namespace.cpp ${L}/fs/src/session.cpp)
set(KAOS_SERVER_syslog_daemon ${KAOS_SRC}/system/servers/syslog_daemon/syslog_daemon.cpp
  ${KAOS_SRC}/system/servers/syslog_daemon/logfile.cpp ${KAOS_FOLDER})
set(KAOS_SERVER_debug_server ${KAOS_SRC}/system/servers/debug_server/debug_server.cpp
  ${KAOS_SRC}/system/servers/debug_server/collect.cpp ${KAOS_SRC}/system/servers/debug_server/files.cpp
  ${KAOS_FOLDER} ${L}/crash/src/crash.cpp
  ${L}/logclient/src/logclient.cpp)
# What every file system server has of the protocol (LLD-06.2), with the queries (LLD-06.5).
set(KAOS_FSCORE ${L}/fsserver/src/core.cpp ${L}/fsserver/src/walk.cpp ${L}/fsserver/src/query.cpp
  ${L}/fsserver/src/notices.cpp   ${L}/query/src/parse.cpp ${L}/query/src/evaluate.cpp ${L}/query/src/plan.cpp)
set(KAOS_FSCORE_KEYS ${KAOS_SRC}/lib/kfs/src/key.cpp ${KAOS_SRC}/lib/unicode/src/unicode.cpp)
set(KAOS_FSCORE_INCLUDES ${L}/query/include ${KAOS_SRC}/lib/ring/include ${KAOS_SRC}/lib/sync/include
  ${KAOS_SRC}/lib/kfs/include
  ${KAOS_SRC}/lib/unicode/include ${KAOS_SRC}/lib/bootfs/include)
# The KFS server is not in KAOS_SERVERS: a host's tests have a stand-in of that name.
set(K ${KAOS_SRC}/system/servers/kfs)
set(KL ${KAOS_SRC}/system/libs/kfs/src)
set(KAOS_SERVER_kfs ${K}/main.cpp ${K}/ringdisk.cpp ${K}/volume.cpp ${KL}/tree.cpp ${KL}/space.cpp ${KL}/commit.cpp
  ${KL}/mount.cpp ${KL}/ops.cpp ${KL}/data.cpp ${KL}/scrub.cpp ${KL}/repair.cpp ${KAOS_SRC}/lib/kfs/src/node.cpp
  ${KAOS_FSCORE_KEYS} ${KAOS_FSCORE}
  ${L}/fsserver/src/service.cpp ${L}/fsserver/src/pages.cpp
  ${L}/deviceclient/src/disk.cpp ${L}/logclient/src/logclient.cpp)
set(KAOS_KFS_INCLUDES ${KAOS_SRC}/system/libs/kfs/include ${KAOS_FSCORE_INCLUDES})
set(V ${KAOS_SRC}/system/servers/vfs)
set(KAOS_SERVER_vfs ${V}/main.cpp ${V}/disks.cpp ${V}/root.cpp ${V}/bootfs.cpp ${V}/tree.cpp
  ${L}/fs/src/session.cpp ${KAOS_SRC}/lib/fdt/src/fdt.cpp ${KAOS_FSCORE} ${KAOS_FSCORE_KEYS}
  ${L}/fsserver/src/service.cpp ${L}/deviceclient/src/deviceclient.cpp
  ${L}/logclient/src/logclient.cpp ${L}/deviceclient/src/disk.cpp ${L}/partition/src/partition.cpp
  ${L}/launch/src/launch.cpp ${L}/imageload/src/client.cpp ${L}/imageload/src/error_text.cpp
  ${L}/debugclient/src/debugclient.cpp)
