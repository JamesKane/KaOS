// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Which files a program sees (LLD-03.4 §4.5, LLD-03.5 §4.4): the lines of its namespace, as a plan.
// The launch makes an export for each.
#pragma once

#include <kaos/policy/policy.hpp>
#include <span>
#include <string>
#include <vector>

namespace kaos::registrar {

struct Mount {
	std::string path;    // in the program's namespace
	std::string source;  // in the system's
	uint32_t rights = 0; // KAOS_FS_*, exactly these
	bool create = false; // the directory is made if it is not there
	friend bool operator==(const Mount&, const Mount&) = default;
};

struct Seen {
	policy::Place place = policy::Place::Elsewhere;
	std::string path;   // of the executable, in the system's namespace
	std::string folder; // its settings directory's name
	std::string tmp;    // the name of its own directory in /tmp
	const policy::Grants* grants = nullptr;
	std::span<const std::string> home; // the names of the directories in /home
	bool safe = false;                 // the safe profile: no add-ons
	bool service = false;              // one of the volume's
};

// At most `most` lines, and no path twice; `left_out`: how many directories of /home did not fit.
std::vector<Mount> mounts_for(const Seen& program, size_t most, size_t& left_out);

} // namespace kaos::registrar
