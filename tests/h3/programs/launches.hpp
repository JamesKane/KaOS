// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a scenario needs to launch the program `service` itself, with other arguments.
#pragma once

#include "service.hpp"

#include <kaos/abi/start.h>
#include <kaos/abi/structs.h>
#include <kaos/launch/launch.hpp>

namespace scenario {

class Launches
{
  public:
	Launches();
	void grant(const char* name, kaos_handle_t h, uint32_t rights, uint8_t kind);
	uint64_t try_start(const char* argument, kaos::launch::Team& team);
	kaos::launch::Team start(const char* argument);
	// Its exit code, when it is dead; then the team is closed.
	int64_t end_of(kaos::launch::Team& team);
	// Of a team that does not get as far as its program: why, when it is dead.
	kaos::launch::Failure failure_of(kaos::launch::Team& team);

	kaos::launch::Request request;
	// Called when the executable is loaded, and nothing else is done yet.
	void (*between)(void* context) = nullptr;
	void* between_context = nullptr;

  private:
	static int64_t wait_dead(const kaos::launch::Team& team);

	kaos::Caller me_;
	kaos::launch::Launcher launcher_;
	kaos::launch::Grant grants_[8];
	kaos_handle_t control_ = 0, sched_ = 0;
};

// The program's own resources (service.manifest), as the loader gives them (LLD-03.3 §3.4).
void check_resources(const kaos::loader::Image& image);

} // namespace scenario
