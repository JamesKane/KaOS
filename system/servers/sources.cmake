# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# What the system's servers with a libroot are made of, on KaOS and on a host. Without lib/, which
# the sub-builds have in their own ways.
set(L ${KAOS_SRC}/system/libs)
set(KAOS_SERVICE_SOURCES ${L}/service/src/service.cpp ${KAOS_SRC}/system/runtime/startup/src/startup.cpp)
set(KAOS_SERVICE_INCLUDES ${L}/crash/include ${L}/debugclient/include ${L}/imageload/include
  ${L}/logclient/include ${L}/service/include ${KAOS_SRC}/system/runtime/startup/include)
set(KAOS_SERVERS loader syslog_daemon debug_server)
set(KAOS_SERVER_loader ${KAOS_SRC}/system/servers/loader/loader.cpp
  ${L}/imageload/src/boot.cpp ${L}/imageload/src/error_text.cpp)
set(KAOS_SERVER_syslog_daemon ${KAOS_SRC}/system/servers/syslog_daemon/syslog_daemon.cpp)
set(KAOS_SERVER_debug_server ${KAOS_SRC}/system/servers/debug_server/debug_server.cpp
  ${KAOS_SRC}/system/servers/debug_server/collect.cpp ${L}/crash/src/crash.cpp
  ${L}/logclient/src/logclient.cpp)
