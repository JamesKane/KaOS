// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The end of the system, as far as the applications are concerned (LLD-03.4 §4.9). `init` does the
// rest.
#pragma once

#include "jobs.hpp"

namespace kaos::registrar {

class Shutdown
{
  public:
	explicit Shutdown(Server& server) : s_(server) {}

	void run();                                                       // its thread
	void serve(std::unique_ptr<BMessage> request, const Asking& who); // which it answers
	bool under_way() const { return __atomic_load_n(&under_way_, __ATOMIC_ACQUIRE) != 0; }

  private:
	static void work(uint64_t shutdown);
	void end(uint64 id);
	bool gone(uint64 id);
	status_t off(bool reboot);

	Server& s_;
	Jobs jobs_;
	uint32_t under_way_ = 0;
};

} // namespace kaos::registrar
