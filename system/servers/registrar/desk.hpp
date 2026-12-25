// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The looper behind every messenger of the registrar's (LLD-03.4 §4.1): roster and clipboard. A
// message for another desk it posts on as it is, so the reply goes straight back.
#pragma once

#include "requests.hpp"
#include "server.hpp"

#include <MessageRunner.h>
#include <deque>
#include <memory>

namespace kaos::registrar {

class RosterDesk : public BLooper
{
  public:
	explicit RosterDesk(Server& server);
	void DispatchMessage(BMessage* message, BHandler* handler) override;

  private:
	struct Asking { // whose badge the message came on
		uint64_t door = 0;
		kaos_koid_t team = 0;
		bool service = false;
		policy::Grants grants;
	};
	struct Watcher {
		kaos_koid_t team;
		BMessenger target;
		uint32 events;
	};
	struct Clip {
		kaos_koid_t owner = 0; // whose it is, but for "system"
		std::unique_ptr<BMessage> data;
		BMessenger source;
		uint32 count = 0;
		std::vector<Watcher> watchers;
	};
	struct Paste { // a READ that came before the app_server said who is active (§4.8)
		std::unique_ptr<BMessage> message;
		bigtime_t until;
	};

	bool who(const BMessage& message, Asking& out);
	void door_gone(uint64_t cookie);
	void serve(BMessage& message, const Asking& who);

	status_t enroll(const BMessage& message, const Asking& who, BMessage& reply);
	status_t info(const BMessage& message, BMessage& reply);
	status_t messenger(const BMessage& message, const Asking& who, BMessage& reply);
	status_t broadcast(const BMessage& message, const Asking& who);
	status_t active(const BMessage& message, const Asking& who);
	// True: it was answered, or will be.
	bool clip(BMessage& message, const Asking& who, BMessage& reply, status_t& status);
	bool may_read(const std::string& name, const Asking& who) const;
	void give(const std::string& name, BMessage& reply) const;
	void pastes(bool all);

	void tell(uint32 what, const Entry& about);
	bool is_app_server(const Asking& who);

	Server& s_;
	std::vector<Watcher> watchers_;
	std::map<std::string, Clip> clips_;
	std::deque<Paste> pastes_;
	std::unique_ptr<BMessageRunner> clock_;
	kaos_koid_t active_ = 0;
	int64 serial_ = 0;
};

} // namespace kaos::registrar
