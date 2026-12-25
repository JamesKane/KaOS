// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Recent documents (LLD-03.4 §4.8), and changes of the policy (LLD-03.5 §3.4): one thread, for both
// are files.
#pragma once

#include "jobs.hpp"
#include "recent.hpp"

namespace kaos::registrar {

class Papers
{
  public:
	explicit Papers(Server& server) : s_(server) {}

	void open(); // before any thread; the files are open
	void run();
	void serve(std::unique_ptr<BMessage> request, const Asking& who); // which it answers
	// An application that registered: the registrar's own entry, which programs do not see.
	void launched(const Entry& app);

  private:
	static void work(uint64_t papers);
	status_t add(const BMessage& message, const Asking& who);
	status_t list(const BMessage& message, const Asking& who, BMessage& reply);
	status_t change_policy(const BMessage& message, const Asking& who, BMessage& reply);
	std::string folder_of(const Asking& who);
	void write();

	Server& s_;
	Jobs jobs_;
	Recents recents_; // the thread's
	bool told_ = false;
};

} // namespace kaos::registrar
