// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The registrar's threads and what they share (LLD-03.4 §4.1). One lock guards all of it, for
// moments: no call to another team is made with it held.
#pragma once

#include "lookups.hpp"
#include "roster.hpp"

#include <Looper.h>
#include <kaos/caller.hpp>
#include <kaos/service/ask.hpp>
#include <kaos/service/lock.hpp>
#include <map>
#include <optional>
#include <string>

namespace kaos::registrar {

using service::Ask;
using service::close;
using service::Hold;
using service::kcall;

// The calling thread's, whichever kit made it.
Caller me();
// Never false: a registrar without its threads ends, and `init` starts another.
void start_thread(void (*body)(uint64_t), uint64_t argument, int32 priority, const char* name);

void log(const std::string& text);

class Server
{
  public:
	// Before any thread. False: it cannot serve.
	bool open();
	void run(); // the threads
	// `init` says that a service became ready, or ended.
	void services_changed();

	// ---- What is known of a team by the badge that it calls with ----
	struct Team {
		policy::Grants grants;
		bool service = false;     // one of init's: it has no entry in the roster
		kaos_handle_t domain = 0; // of those that the registrar launched
		std::string name, path;
		uint64_t exe = 0;     // the volume and the node of its program, for the loader
		int64_t rt_given = 0; // parts per million of a core
		uint32_t doors = 0;   // messengers by MESSENGER that are alive
	};
	// A messenger that the registrar gave away, by its cookie.
	struct Door {
		kaos_koid_t badge = 0; // whose lookup badge asked for it
		kaos_koid_t team = 0;  // whose it is: another one, once a spawned child has registered
	};

	service::Lock lock;
	std::map<kaos_koid_t, Team> teams; // what follows is all under the lock
	std::map<uint64_t, Door> doors;
	uint64_t next_door = 1;
	Lookups lookups;
	Roster roster;
	uint8_t boot[16]{};
	bool safe = false;

	BLooper* desk = nullptr; // whom the messengers mean

  private:
	// ---- lookup.cpp ----
	static void receive(uint64_t server);
	static void work(uint64_t service);
	void take(Ask& ask);
	void look_up(Ask& ask, kaos_koid_t team);
	void give_door(Ask& ask, kaos_koid_t team);
	void give_context(Ask& ask, kaos_koid_t team);
	void crashed(Ask& ask);
	void gone(kaos_koid_t team);
	// The asker's own badge of the service. False: not now.
	enum class Session : uint8_t { Made, Refused, Later };
	Session session(const Caller& c, int number, kaos_handle_t server, const Lookups::Waiting& who,
	                kaos_handle_t& badge);
	uint32_t find(const Caller& c, int number, kaos_handle_t& server, uint64_t& generation);
	void wake(int number);
	void answer(const Caller& c, const std::vector<uint64_t>& tokens, uint32_t tag, int number = 0,
	            const Lookups::Kept& kept = {});

	uint32_t changes_ = 0;        // services_changed()
	std::vector<uint32_t> turns_; // for each service: it changes when there is something to do
};
extern Server* g_server;

} // namespace kaos::registrar
