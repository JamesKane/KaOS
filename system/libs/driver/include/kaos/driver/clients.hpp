// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Who has a node of this driver open (LLD-05.1 §3.1, §4.8). The device_manager mints the badges, so
// their value is to be trusted; the driver learns of one at its first message and of its end by
// BADGE_GONE. No calls: it runs on a host.
#pragma once

#include <kaos/driver/status.hpp>

namespace kaos::driver {

inline constexpr uint32_t kClientsMax = 256, kNodesMax = 256;

struct Client {
	uint64_t badge = 0; // 0: a free place
	uint8_t index = 0;  // the node's, in this driver
	uint8_t access = 0; // KAOS_ACCESS_*
	uint16_t place = 0; // below kClientsMax: for what a driver keeps for each
};

class Clients
{
  public:
	// The client that a message came from, if it may do what needs `access`. Its first message
	// makes it one.
	Expected<Client*> of(uint64_t badge, [[maybe_unused]] uint8_t access)
	{
		const auto index = static_cast<uint8_t>(badge >> KAOS_DEVICE_BADGE_INDEX_SHIFT);
		[[maybe_unused]] const uint64_t serial = badge & KAOS_DEVICE_BADGE_SERIAL;
		if ((badge >> KAOS_DEVICE_BADGE_KIND_SHIFT & KAOS_DEVICE_BADGE_KIND_MASK) !=
		    KAOS_DEVICE_CLIENT) {
			return {Status::NotAllowed, nullptr};
		}
#ifndef KAOS_DRIVER_FLAW_STALE
		if (serial <= (own(badge) ? gone_own_ : gone_)[index]) {
			return {Status::Gone, nullptr};
		}
#endif
		Client* free = nullptr;
		Client* c = find(badge, free);
		if (c == nullptr) {
			if (free == nullptr) {
				return {Status::Limit, nullptr};
			}
			c = free;
			*c = {.badge = badge,
			      .index = index,
			      .access = static_cast<uint8_t>(badge >> KAOS_DEVICE_BADGE_ACCESS_SHIFT),
			      .place = static_cast<uint16_t>(free - clients_)};
		}
#ifndef KAOS_DRIVER_FLAW_ACCESS
		if ((uint32_t{access} & ~uint32_t{c->access}) != 0) {
			return {Status::NotAllowed, c};
		}
#endif
		return {Status::Ok, c};
	}
	// The serial of a badge that the driver mints itself; the manager's are counted by themselves.
	uint64_t next_own() { return ++own_; }
	static bool own(uint64_t badge) { return (badge & KAOS_DEVICE_BADGE_OWN) != 0; }
	// It was closed: `f(Client&)` if it ever said anything.
	template <class F> void closed(uint64_t badge, F&& f)
	{
		Client* free = nullptr;
		if (Client* const c = find(badge, free); c != nullptr) {
			f(*c);
			*c = {};
		}
	}
	// The node is gone, and with it all badges for it up to the serial `last`, and the driver's
	// own.
	template <class F> void withdrawn(uint8_t index, uint64_t last, F&& f)
	{
		gone_[index] = last > gone_[index] ? last : gone_[index];
		gone_own_[index] = own_;
		for (Client& c : clients_) {
			if (c.badge != 0 && c.index == index &&
			    (own(c.badge) || (c.badge & KAOS_DEVICE_BADGE_SERIAL) <= last)) {
				f(c);
				c = {};
			}
		}
	}

  private:
	Client* find(uint64_t badge, Client*& free)
	{
		for (Client& c : clients_) {
			if (c.badge == badge && badge != 0) {
				return &c;
			}
			free = c.badge == 0 && free == nullptr ? &c : free;
		}
		return nullptr;
	}
	Client clients_[kClientsMax]{};
	uint64_t gone_[kNodesMax]{}, gone_own_[kNodesMax]{}, own_ = 0;
};

} // namespace kaos::driver
