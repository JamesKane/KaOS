// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The team's one way to the registrar (LLD-03.4). When the registrar starts again, the way is made
// again, with what the team had said on it: its registration, and its watchers (§4.10).
#pragma once

#include "../looper/applink.hpp"

#include <Locker.h>
#include <kaos/abi/types.h>
#include <kaos/caller.hpp>
#include <string>
#include <vector>

namespace BPrivate {

// How this team was started. libbe has it from the startup block (startup.cpp), the tests' programs
// from their own.
struct LaunchFacts {
	kaos_handle_t registrar = 0, lookup = 0; // slots 1 and 5; the team's to keep
	uint32 flags = 0;                        // B_SINGLE_LAUNCH...
	std::vector<const char*> argv;
};
const LaunchFacts& launch_facts();
std::string launch_directory(); // the working one; empty: unknown
kaos::Caller launch_caller();   // the calling thread's

class Link final : public AppLink
{
  public:
	enum class Mode : uint8 {
		again, // may be asked twice: a registrar that dies over it is followed by another
		once,  // may not, and takes the time that it takes: a user may have to answer
	};
	// The answer's `error`. B_NO_INIT: this team has no registrar. B_TIMED_OUT: there was none for
	// 10 s. B_ERROR: it died, and may have done it.
	status_t ask(const BMessage& request, BMessage& reply, Mode mode = Mode::again);
	status_t ask(const BMessage& request); // where the error is all there is to know

	// `start` has a "target". The next registrar is told of it too, until the `stop` that has the
	// same target and "name".
	status_t watch(const BMessage& start);
	status_t unwatch(const BMessage& stop, uint32 start);

	uint64 age(); // of the registrar that answers now: how many there have been

	bool arguments(BMessage& message) override;
	status_t enroll(const char* signature, BHandler* application) override;
	void withdraw() override;
	void lost(const BMessage& notice) override;
	void again(uint64 age); // the way of that age has ended; takes its time

  private:
	enum class Sent : uint8 { answered, failed, dead, dead_with_it };
	static Sent send(const BMessenger& to, const BMessage& request, BMessage& reply,
	                 bigtime_t until, status_t& status);
	bool current(BMessenger& to, uint64& age);
	status_t renew(uint64 broken, bigtime_t until);
	Sent enroll(const BMessenger& to, uint64 age, bigtime_t until, BMessage& reply,
	            status_t& status);
	void hand_over(team_id other);
	void forget_watcher(const BMessage& like, uint32 start);

	BLocker renewing_{"registrar renew"}; // held over calls to the registrar
	std::string signature_;               // these two are its
	BHandler* application_ = nullptr;     // registered, or null

	BLocker lock_{"registrar link"};
	BMessenger to_;
	uint64 age_ = 0; // how many ways there have been
	std::vector<BMessage> watchers_;
};
Link& registrar_link();

} // namespace BPrivate
