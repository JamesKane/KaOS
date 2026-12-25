# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The kits' sources and public headers, for KaOS and for the host's tests.
set(K ${CMAKE_CURRENT_LIST_DIR})
set(KAOS_KIT_HEADERS "")
foreach(kit IN ITEMS app interface kernel storage support)
  list(APPEND KAOS_KIT_HEADERS ${K}/${kit}/headers)
endforeach()
# BMessage and what it holds: no thread, no other team.
set(KAOS_BE_MESSAGE_SOURCES
  ${K}/app/message/Message.cpp ${K}/app/message/PropertyInfo.cpp ${K}/app/message/caps.cpp
  ${K}/app/message/specifiers.cpp ${K}/app/message/message_data.cpp
  ${K}/interface/geometry.cpp ${K}/storage/refs.cpp
  ${K}/support/DataIO.cpp ${K}/support/Flattenable.cpp ${K}/support/String.cpp
  ${K}/support/StringList.cpp)
# On the Kernel Kit's locks, and on dlsym().
set(KAOS_BE_SUPPORT_SOURCES ${K}/support/Archivable.cpp ${K}/support/Locker.cpp)
# Loopers, handlers and messengers, on what looper/system.hpp asks for.
set(KAOS_BE_LOOPER_SOURCES ${K}/app/looper/Application.cpp ${K}/app/looper/Delivery.cpp ${K}/app/looper/Handler.cpp
  ${K}/app/looper/Invoker.cpp ${K}/app/looper/Looper.cpp ${K}/app/looper/MessageRunner.cpp
  ${K}/app/looper/Messenger.cpp ${K}/app/looper/core.cpp ${K}/app/looper/scripting.cpp ${K}/app/looper/waiting.cpp ${K}/support/List.cpp)
# The road to other teams (LLD-04.2), on the kernel's own calls.
set(KAOS_BE_TRANSPORT_SOURCES ${K}/app/transport/dispatcher.cpp ${K}/app/transport/grants.cpp
  ${K}/app/transport/incoming.cpp ${K}/app/transport/kernel.cpp ${K}/app/transport/outgoing.cpp
  ${K}/app/transport/way.cpp)
# The Storage Kit's classes (HLD-06 §5.2), on the file protocol's client and on what
# storage/private/storage.hpp asks for.
set(KAOS_BE_STORAGE_SOURCES ${K}/storage/CopyCheck.cpp ${K}/storage/Directory.cpp ${K}/storage/Entry.cpp ${K}/storage/File.cpp
  ${K}/storage/Dates.cpp ${K}/storage/Monitor.cpp ${K}/storage/Node.cpp ${K}/storage/NodeInfo.cpp ${K}/storage/Path.cpp ${K}/storage/Query.cpp ${K}/storage/Statable.cpp ${K}/storage/Storage.cpp
  ${K}/storage/SymLink.cpp ${K}/storage/Volume.cpp ${K}/storage/Volumes.cpp
  ${K}/../libs/fs/src/namespace.cpp ${K}/../libs/fs/src/session.cpp)
set(KAOS_BE_STORAGE_INCLUDES ${K}/../libs/fs/include ${K}/../libs/service/include ${K}/../../lib/sync/include
  ${K}/../../lib/ring/include)
# The way to the registrar (LLD-03.4), on what roster/link.hpp asks for.
# Its storage classes ask the registrar too: the programs that have it have both.
set(KAOS_BE_ROSTER_SOURCES ${K}/app/roster/Clipboard.cpp ${K}/app/roster/Roster.cpp ${K}/app/roster/link.cpp
  ${K}/../libs/lookup/src/lookup.cpp
  ${K}/storage/AppFileInfo.cpp ${K}/storage/MimeType.cpp ${K}/storage/Resources.cpp ${K}/../servers/registrar/mime.cpp
  ${K}/../libs/sniff/src/sniff.cpp ${K}/../../lib/elf/src/elf.cpp)
set(KAOS_BE_ROSTER_INCLUDES ${K}/../libs/lookup/include ${K}/../libs/policy/include ${K}/../libs/sniff/include
  ${K}/../../lib/elf/include)
# libbe, for KaOS.
set(KAOS_BE_SOURCES ${KAOS_BE_MESSAGE_SOURCES} ${KAOS_BE_SUPPORT_SOURCES} ${KAOS_BE_LOOPER_SOURCES}
  ${KAOS_BE_TRANSPORT_SOURCES} ${KAOS_BE_STORAGE_SOURCES} ${KAOS_BE_ROSTER_SOURCES} ${K}/app/roster/startup.cpp ${K}/app/transport/page.cpp ${K}/app/transport/ports.cpp
  ${K}/app/looper/system.cpp ${K}/app/message/handles.cpp)
