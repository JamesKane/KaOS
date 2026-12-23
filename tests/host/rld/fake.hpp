// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// system.hpp for the host: a loader service that is a directory of files, and images that lie in
// this process's memory but never run. What the linker would call is written down instead.
#pragma once

#include "linker.hpp"

#include <map>
#include <string>
#include <vector>

namespace rldtest {

struct Fake {
	std::map<std::string, std::string> files; // path in the team → file on the host
	std::vector<uint64_t> called;             // initialisers, finalisers and resolvers, in order
	uint64_t resolver_answer = 0x1234;
	uint32_t breaks = 0;
	int mapped = 0; // images and runs of pages that are mapped
	int released = 0;
	std::map<uint64_t, uint64_t> read_only; // address → pages

	Fake(); // a new fake is the one in use, and puts back a new g_linker
	~Fake();
	void add(const std::string& path, const std::string& file) { files[path] = file; }
};
extern Fake* g_fake;

// A thread that has the linker's thread pointer.
class Thread
{
  public:
	Thread();
	~Thread();
	KaosTlsArea area{};
};

} // namespace rldtest
