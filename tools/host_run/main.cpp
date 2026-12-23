// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What tools/host-run starts (LLD-12.2 §5.3): a boot image's init in real time, its log on this
// terminal.
//
//   host_run [--stop <program>] [--until <text of the log>] <manifest line>...
#include <cstdio>
#include <cstring>
#include <kaos/syshost/syshost.hpp>

using namespace kaos::hosttest;

// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char** argv)
{
	Options o;
	o.clock = ClockMode::Real;
	o.wall_limit = 0;
	o.echo = true;
	std::string until;
	int i = 1;
	for (; i + 1 < argc && std::strncmp(argv[i], "--", 2) == 0; i += 2) {
		(std::strcmp(argv[i], "--stop") == 0 ? o.stop_first : until) = argv[i + 1];
	}
	for (; i < argc; i++) {
		o.bootfs.emplace_back(argv[i]);
	}
	if (o.bootfs.empty()) {
		std::fprintf(stderr, "host_run [--stop <program>] [--until <text>] <manifest line>...\n");
		return 2;
	}
	SysHost s(o);
	const Team init = s.start_first();
	if (!until.empty()) { // `init` itself never ends
		s.wait_log(until);
		s.end_all();
		const std::string wrong = s.failures(), log = s.log();
		std::fprintf(stderr, "%s", wrong.c_str());
		return wrong.empty() && log.find(until + "with code 0\n") != std::string::npos ? 0 : 1;
	}
	const ExitStatus e = s.wait(init);
	s.end_all();
	const std::string wrong = s.failures();
	std::fprintf(stderr, "%sinit ended with %lld\n", wrong.c_str(), static_cast<long long>(e.code));
	return e.code == 0 && wrong.empty() ? 0 : 1;
}
