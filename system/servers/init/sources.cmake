# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# What `init` is made of, on KaOS and on a host.
set(KAOS_INIT_SOURCES
  ${KAOS_SRC}/system/servers/init/entry.cpp
  ${KAOS_SRC}/system/servers/init/faults.cpp
  ${KAOS_SRC}/system/servers/init/main.cpp
  ${KAOS_SRC}/system/servers/init/server.cpp
  ${KAOS_SRC}/system/libs/crash/src/crash.cpp
  ${KAOS_SRC}/system/libs/debugclient/src/debugclient.cpp
  ${KAOS_SRC}/system/libs/imageload/src/boot.cpp ${KAOS_SRC}/system/libs/imageload/src/reply.cpp
  ${KAOS_SRC}/system/libs/imageload/src/client.cpp
  ${KAOS_SRC}/system/libs/imageload/src/error_text.cpp
  ${KAOS_SRC}/system/libs/launch/src/launch.cpp
  ${KAOS_SRC}/system/libs/logclient/src/logclient.cpp
  ${KAOS_SRC}/system/libs/servicetable/src/servicetable.cpp
  ${KAOS_SRC}/system/runtime/startup/src/startup.cpp)
set(KAOS_INIT_INCLUDES
  ${KAOS_SRC}/system/libs/crash/include
  ${KAOS_SRC}/system/libs/debugclient/include
  ${KAOS_SRC}/system/libs/imageload/include
  ${KAOS_SRC}/system/libs/launch/include
  ${KAOS_SRC}/system/libs/logclient/include
  ${KAOS_SRC}/system/libs/service/include
  ${KAOS_SRC}/system/libs/servicetable/include
  ${KAOS_SRC}/system/runtime/startup/include)
