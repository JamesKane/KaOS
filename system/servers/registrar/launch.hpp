// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Starting programs (LLD-03.4 §4.3 to §4.5): four workers find the program, ask the policy about
// the very bytes that will run, and make the team; a thread for 60 teams each sees them end.
#pragma once

#include "mounts.hpp"
#include "server.hpp"

#include <Message.h>
#include <deque>
#include <kaos/launch/launch.hpp>
#include <kaos/loader/client.hpp>
#include <kaos/startup/chacha20.hpp>
#include <memory>
#include <set>

namespace kaos::registrar {

class Launches
{
  public:
	explicit Launches(Server& server) : s_(server) {}

	// Before any thread; the files are open. False: nothing can be launched.
	bool open();
	void run(); // the threads
	// LAUNCH, whose reply goes to whoever sent it.
	void launch(std::unique_ptr<BMessage> request, const Asking& who);
	// FIND_APP: the program that a launch of the same would start. For any thread.
	status_t find(const BMessage& message, const Asking& who, entry_ref& ref,
	              std::string& signature);
	// LLD-03.5 §3.4, for one who may. For any thread.
	status_t change_policy(const BMessage& message, BMessage& reply);
	// The registrar that was before (§4.10): its teams are watched again.
	void take_over();
	// The services of the volume (§4.7, LLD-03.2 §4.5), from START on: a thread of its own.
	void start_services();

  private:
	struct Order { // one LAUNCH
		std::shared_ptr<BMessage> request;
		Asking who;
		std::vector<std::string> argv; // without the program
		std::string cwd;
		std::vector<BMessage> messages; // B_REFS_RECEIVED is the last
		entry_ref document;
		bool background = false;
		Launched answer;
	};
	struct Choice { // a file that may be the program
		std::string path;
		OpenFile file;
		std::string signature; // that was looked for; empty: the file was given
		bool may_run = false;  // the sender may execute it itself
	};
	struct Known { // what the file's own bytes say
		launch::Prepared exe;
		policy::Manifest manifest;
		policy::Place place = policy::Place::Elsewhere;
		std::string folder;
		policy::Digest digest{};
		policy::Grants grants;
		std::vector<std::string> file_types;
		bool found = false;
	};
	struct Plan;
	struct Taken;
	struct Table;
	struct Watched {
		uint64 id = 0; // the roster's
		launch::Team team;
		std::string tmp;             // its directory, which goes with it
		uint64_t register_until = 0; // 0: that is over
	};
	struct Watch {
		service::Lock lock;
		Launches* owner = nullptr;
		kaos_handle_t set = 0, bell = 0;
		std::map<uint64_t, Watched> teams; // by koid
	};

	static void work(uint64_t launches);
	static void watch(uint64_t watch);
	void run(Order& order);
	status_t choose_file(Order& order, std::vector<Choice>& out);
	status_t choose_type(const std::string& type, const Asking& who, std::vector<Choice>& out);
	// B_ENTRY_NOT_FOUND: it is not what was looked for, and the next one is tried.
	status_t start(Order& order, Choice& choice);
	uint32_t prepare(const Caller& c, const Choice& choice, launch::Request& r, Known& out);
	void judge(const Choice& choice, Known& known);
	uint64_t make(const Caller& c, launch::Request& r, Plan& plan, const Order& order,
	              launch::Team& team);
	static void decide(const std::string& path, Known& known, const policy::Record* record);
	// ---- starter.cpp ----
	static void starter(uint64_t launches);
	void read_table(Table& table);
	void take_starts(const Table& table);
	uint64_t start_service(const Caller& c, const std::string& path, const Taken& taken);
	static uint64 add_service(const Plan& plan, kaos_koid_t team); // to the roster, with the lock
	static std::vector<kaos_koid_t> service_teams(const Caller& c);
	bool may_give(const Asking& who, const std::string& path);
	bool stands(size_t record);
	static void deliver(Roster::Begun&& begun);
	void answer(std::vector<Launched>&& to, status_t status, int64 team);
	void look_after(uint64 id, const launch::Team& team, const std::string& tmp);
	void ended(Watched&& team);
	void write_roster();
	status_t write_policy();

	Server& s_;
	launch::Launcher launcher_;
	policy::Policy policy_;
	service::Lock policy_lock_; // it is held over questions to the file system
	service::Lock file_lock_;   // one writes the roster's file at a time
	service::Lock queue_lock_;
	std::deque<Order> queue_;
	uint32_t turn_ = 0;
	service::Lock watches_lock_;
	std::deque<Watch> watches_;
	uint64 random();
	service::Lock random_lock_;
	ChaCha20 random_;
	bool told_ = false; // that the roster cannot be kept
};

} // namespace kaos::registrar
