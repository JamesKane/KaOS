// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Which of the files with one signature is the program (LLD-03.4 §4.3).
#pragma once

#include <array>
#include <kaos/policy/policy.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace kaos::registrar {

using Version = std::array<uint32_t, 4>; // the greater is the newer

struct Candidate {
	policy::Place place = policy::Place::Elsewhere;
	std::string path;
	std::string signature; // that is inside the file, checked
	Version version{};
	bool in_trash = false;
};

// The candidates that may be `signature`, the best first: the caller takes the first that it may
// use. By place, then the highest version, then the path, so that the order is always the same.
std::vector<const Candidate*> choose(std::string_view signature,
                                     const std::vector<Candidate>& candidates);

} // namespace kaos::registrar
