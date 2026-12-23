// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `h3.calls` (LLD-12.2 §8): P1's user programs, from the sources that QEMU runs, give the same last
// line here; and the kernel answers no call with a status that tests/abi/call-statuses.txt lacks.
#include "h3_test.hpp"

#include <fstream>
#include <kaos/abi/status.h>
#include <map>
#include <regex>
#include <sstream>

using namespace kaos::hosttest;

namespace {

using Key = std::pair<std::uint64_t, int>; // the call, and its operation or -1

std::map<Key, std::set<std::uint64_t>> table()
{
	const std::string dir = KAOS_ABI_TESTS;
	std::map<std::string, std::uint64_t> num;
	std::map<Key, std::set<std::uint64_t>> out;
	std::string line;
	for (std::ifstream in(dir + "/abi1.golden"); std::getline(in, line);) {
		std::istringstream w(line);
		std::string kind, name, value;
		if (w >> kind >> name >> value && kind == "const") {
			num[name] = std::stoull(value, nullptr, 0);
		}
	}
	for (std::ifstream in(dir + "/call-statuses.txt"); std::getline(in, line);) {
		std::istringstream w(line.substr(0, line.find('#')));
		std::string call, s;
		if (!(w >> call) || line.find(" waits ") != std::string::npos ||
		    line.find(" never") != std::string::npos) {
			continue;
		}
		const std::size_t dot = call.find('.');
		int op = -1;
		if (dot != std::string::npos) {
			const std::string group =
			    call.starts_with("THREAD_CTL") ? "THREAD" : call.substr(0, dot);
			op = int(num.at("KAOS_" + group + "_OP_" + call.substr(dot + 1)));
		}
		auto& set = out[{num.at("KAOS_SYS_" + call.substr(0, dot)), op}];
		while (w >> s) {
			if (!(flaw("status") && call == "SIGNAL_CREATE" && s == "OK")) {
				set.insert(num.at("KAOS_" + s));
			}
		}
	}
	return out;
}

// The boot image that `manifest` of tests/qemu describes; the program's last line must match.
void same(kaos::ktest::Context& kt_, const std::string& manifest, const char* last)
{
	Options o;
	o.wall_limit = 25'000'000'000;
	o.echo = env("KAOS_H3_ECHO") != nullptr;
	std::string line;
	for (std::ifstream in(std::string(KAOS_MANIFESTS "/") + manifest + ".manifest");
	     std::getline(in, line);) {
		if (line.starts_with("file ")) {
			line = std::regex_replace(line, std::regex(" files/"), " ");
			o.bootfs.push_back(line);
		}
	}
	SysHost s(o);
	(void)s.start_first();
	s.wait_log("selftest="); // as QEMU's run ends: a program may leave threads that never start
	const std::string log = s.log();
	std::printf("%s", log.c_str());
	const std::size_t end = log.find_last_not_of('\n');
	const std::string text = end == std::string::npos ? "" : log.substr(0, end + 1);
	CHECK_MSG(std::regex_match(text.substr(text.rfind('\n') + 1), std::regex(last)),
	          "the last line is not what QEMU's is");
	static const auto s_table = table();
	if (env("KAOS_H3_STATUSES") != nullptr) {
		for (const auto& [call, op, status] : s.statuses()) {
			std::printf("call %llu op %llu status %llu\n", (unsigned long long)call,
			            (unsigned long long)op, (unsigned long long)status);
		}
	}
	for (const auto& [call, op, status] : s.statuses()) {
		auto at = s_table.find({call, -1});
		at = at != s_table.end() ? at : s_table.find({call, int(op)});
		const bool ok =
		    at == s_table.end() ? status == KAOS_UNSUPPORTED : at->second.contains(status);
		if (!ok) {
			std::printf("call %llu op %llu gave status %llu\n", (unsigned long long)call,
			            (unsigned long long)op, (unsigned long long)status);
		}
		CHECK_MSG(ok, "a status that call-statuses.txt does not have");
	}
	CHECK(fine(s));
}

} // namespace

KTEST_CASE(calls, waits)
{
	same(kt_, "waits", "waits: took=1000 events=63 rounds=1000 calls=400 selftest=ok");
}
KTEST_CASE(calls, addr)
{
	same(kt_, "addr", "addr: turns=1000 sum=8000 joined=2 selftest=ok");
}
KTEST_CASE(calls, ipc)
{
	same(kt_, "ipc", "ipc: callers=[1-4] .*selftest=ok");
}
KTEST_CASE(calls, statuses)
{
	same(kt_, "statuses", "statuses: calls=[0-9]+ cases=[0-9]+ selftest=ok");
}
KTEST_CASE(calls, ring)
{
	same(kt_, "ring", "ring: .*selftest=ok");
}
KTEST_CASE(calls, deaths)
{
	same(kt_, "deaths", "deaths: .*selftest=ok");
}
KTEST_CASE(calls, tree)
{
	same(kt_, "tree", "tree: .*selftest=ok");
}
KTEST_CASE(calls, pager)
{
	same(kt_, "pager", "pager: clients=[1-4] pages=[0-9]+ asked=enough selftest=ok");
}
