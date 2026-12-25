// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a child gets of its parent's descriptors (LLD-10.3 §4.1, §8 `spawn.actions`), against a map;
// a script's first line; and which child waitpid() reports.
#include "spawn/plan.hpp"
#include "spawn/table.hpp"

#include <algorithm>
#include <array>
#include <kaos/ktest/ktest.hpp>
#include <map>
#include <random>
#include <string>
#include <vector>

using kaos::root::read_script_line;
using kaos::root::ScriptLine;

namespace {

struct File {
	int refs = 0;
};
void take(File& f)
{
	f.refs++;
}
void drop(File* f)
{
	f->refs--;
}
using Plan = kaos::root::FdPlan<File, take, drop>;

struct Want {
	File* file;
	bool closes;
	bool operator==(const Want&) const = default;
};
std::map<int, Want> all_of(const Plan& p)
{
	std::map<int, Want> m;
	for (uint32_t i = 0; i < p.count(); i++) {
		m[p[i].fd] = {.file = p[i].file, .closes = p[i].closes};
	}
	return m;
}

} // namespace

KTEST_CASE(spawn, actions)
{
	std::mt19937 rng(unsigned(kt_.seed + 1));
	std::array<File, 8> files;
	for (int round = 0; round < 500; round++) {
		{
			Plan plan;
			std::map<int, Want> model;
			for (int step = 0; step < 100; step++) {
				const int fd = int(rng() % 40), to = rng() % 4 == 0 ? fd : int(rng() % 40);
				const auto it = model.find(fd);
				switch (rng() % 4) {
				case 0: {
					File& f = files[rng() % files.size()];
					const bool closes = rng() % 2 == 0;
					take(f);
					REQUIRE(plan.put(fd, &f, closes));
					model[fd] = {.file = &f, .closes = closes};
					break;
				}
				case 1: {
					bool memory = false;
					REQUIRE(plan.dup(fd, to, memory) == (it != model.end()));
					REQUIRE(memory);
					if (it != model.end()) { // also of fd to itself: it stays open in the child
						model[to] = {.file = it->second.file, .closes = false};
					}
					break;
				}
				case 2:
					REQUIRE(plan.remove(fd) == (it != model.end()));
					model.erase(fd);
					break;
				default:
					REQUIRE(plan.find(fd) == (it != model.end() ? it->second.file : nullptr));
				}
				REQUIRE(all_of(plan) == model);
				REQUIRE(plan.count() == model.size());
			}
			plan.drop_closing();
			std::erase_if(model, [](const auto& e) { return e.second.closes; });
			REQUIRE(all_of(plan) == model);
			for (const File& f : files) {
				REQUIRE(f.refs == std::count_if(model.begin(), model.end(), [&](const auto& e) {
					        return e.second.file == &f;
				        }));
			}
		}
		REQUIRE(std::all_of(files.begin(), files.end(), [](const File& f) { return f.refs == 0; }));
	}
}

KTEST_CASE(spawn, script_line)
{
	struct Line {
		const char* text;
		const char* interpreter; // null: it is no such line
		const char* argument;
	};
	constexpr Line kLines[] = {
	    {.text = "#!/bin/sh\n", .interpreter = "/bin/sh", .argument = nullptr},
	    {.text = "#! /bin/sh \t\r\nmore\n", .interpreter = "/bin/sh", .argument = nullptr},
	    {.text = "#!/bin/env a b \n", .interpreter = "/bin/env", .argument = "a b"},
	    {.text = "#!\t/x \t -e\n", .interpreter = "/x", .argument = "-e"},
	    {.text = "#!/bin/sh", .interpreter = nullptr, .argument = nullptr}, // no end
	    {.text = "#!\n", .interpreter = nullptr, .argument = nullptr},
	    {.text = "#!   \n/bin/sh\n", .interpreter = nullptr, .argument = nullptr},
	    {.text = "#\n!", .interpreter = nullptr, .argument = nullptr},
	    {.text = "#!", .interpreter = nullptr, .argument = nullptr},
	    {.text = "", .interpreter = nullptr, .argument = nullptr},
	};
	for (const Line& l : kLines) {
		const std::string text = l.text;
		std::vector<char> line(text.begin(), text.end()); // as large as it says, for ASan
		line.push_back('x');
		ScriptLine got;
		REQUIRE(read_script_line(line.data(), text.size(), got) == (l.interpreter != nullptr));
		if (l.interpreter != nullptr) {
			REQUIRE(std::string(got.interpreter) == l.interpreter);
			REQUIRE((got.argument == nullptr) == (l.argument == nullptr));
			REQUIRE(l.argument == nullptr || std::string(got.argument) == l.argument);
		}
	}
}
