// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What tools/host-run starts (LLD-12.2 §5.3): a boot image's init in real time, its log on this
// terminal.
//
//   host_run [--stop <program>] <manifest line>...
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
	int i = 1;
	if (argc > 2 && std::strcmp(argv[1], "--stop") == 0) {
		o.stop_first = argv[2];
		i = 3;
	}
	for (; i < argc; i++) {
		o.bootfs.emplace_back(argv[i]);
	}
	if (o.bootfs.empty()) {
		std::fprintf(stderr, "host_run [--stop <program>] <manifest line>...\n");
		return 2;
	}
	SysHost s(o);
	const ExitStatus e = s.wait(s.start_first());
	s.end_all();
	const std::string wrong = s.failures();
	std::fprintf(stderr, "%sinit ended with %lld\n", wrong.c_str(), static_cast<long long>(e.code));
	return e.code == 0 && wrong.empty() ? 0 : 1;
}
