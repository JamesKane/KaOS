// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Between libbe and the servers that introduce teams to each other: the registrar and the
// app_server (LLD-04.3 §4.2, D-131). Private: no program uses it.
#pragma once

#include <Messenger.h>
#include <kaos/abi/types.h>

namespace BPrivate {

// Whose a message is, by the badge that it came on and not by what it says.
enum class Origin : uint8 { none, local, grant, system };
struct MessageOrigin {
	Origin origin;
	uint64 cookie; // of the messenger that it came by
};
B_PUBLIC MessageOrigin message_origin(const BMessage& message);

// `tell`: the handler gets kGrantGone when nobody has the messenger any more.
B_PUBLIC BMessenger messenger_for(BHandler* handler, uint64 cookie, bool tell);
inline constexpr uint32 kGrantGone = '_GGN'; // with "cookie"
// Whoever has it by a badge has nothing now.
B_PUBLIC status_t revoke(const BMessenger& messenger);

// A messenger as a badge for another team, and back; the badge is libbe's then.
B_PUBLIC status_t mint(const BMessenger& messenger, kaos_handle_t* badge);
B_PUBLIC BMessenger messenger_over(kaos_handle_t badge);

} // namespace BPrivate
