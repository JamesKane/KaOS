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
  ${K}/app/message/Message.cpp ${K}/app/message/caps.cpp ${K}/app/message/message_data.cpp
  ${K}/interface/geometry.cpp ${K}/storage/refs.cpp
  ${K}/support/DataIO.cpp ${K}/support/Flattenable.cpp ${K}/support/String.cpp)
# On the Kernel Kit's locks, and on dlsym().
set(KAOS_BE_SUPPORT_SOURCES ${K}/support/Archivable.cpp ${K}/support/Locker.cpp)
# libbe, for KaOS.
set(KAOS_BE_SOURCES ${KAOS_BE_MESSAGE_SOURCES} ${KAOS_BE_SUPPORT_SOURCES} ${K}/app/message/handles.cpp)
