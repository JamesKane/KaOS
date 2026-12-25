// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What launch.cpp and starter.cpp share: a team that is being made.
#pragma once

#include "launch.hpp"

namespace kaos::registrar {

policy::Place place_of(const std::string& path);

// TAKE_START's answer (LLD-03.2 §3.3), and what the table says.
struct Launches::Taken {
	uint32_t index = 0;
	uint64_t attempt = 0;
	kaos_handle_t endpoint = 0, control = 0, init = 0; // endpoint 0: it has none
	std::string signature;
	std::vector<std::string> args;
	uint32_t authorities = 0;

	Taken() = default;
	Taken(const Taken&) = delete;
	Taken& operator=(const Taken&) = delete;
	~Taken()
	{
		close(endpoint);
		close(control);
		close(init);
	}
};

// What a team starts with, and what has to live until it does.
struct Launches::Plan {
	Server* server = nullptr;
	Launches* launches = nullptr;
	uint64 id = 0; // the roster's
	const Known* known = nullptr;
	std::string name, path, tmp;
	uint32_t vfs_flags = 0;
	std::vector<Mount> lines;
	const Taken* service = nullptr; // it is one of the volume's, and `init` watches it
	std::vector<launch::Grant> grants;
	kaos_handle_t factory = 0; // a tool's
	launch::Request* request = nullptr;
	kaos_handle_t vfs = 0, lookup = 0, desk = 0;

	Plan() = default;
	Plan(const Plan&) = delete;
	Plan& operator=(const Plan&) = delete;
	~Plan()
	{
		close(vfs);
		close(lookup);
		close(desk);
		close(factory);
	}
	static uint64_t domain(void* context, uint32_t authorities, kaos_handle_t& domain,
	                       kaos_koid_t& koid);
	void forget(kaos_koid_t koid) const;
};

} // namespace kaos::registrar
