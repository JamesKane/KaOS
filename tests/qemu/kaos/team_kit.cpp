// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// tests/h3/programs/messages.cpp on KaOS: what kernel_kit.cpp and the test are on the host. The
// service "broker" knows the others and hands their badges on.
#include "../../h3/programs/kernel_kit.hpp"
#include "../../h3/programs/messages.hpp"
#include "broker.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <kaos/abi/calls.h>
#include <kaos/abi/structs.h>
#include <kaos/abi/syscall.h>

void end_team(int code)
{
	std::exit(code);
}
void write_log(const char* text)
{
	broker::line("messages: %s\n", text);
}
uint64 frames_charged()
{
	kaos_domain_info info{};
	(void)kaos_syscall(KAOS_SYS_DOMAIN_INFO, broker::own_domain(), reinterpret_cast<uint64>(&info),
	                   0, 0, 0, 0);
	return info.frames_used;
}

// messages <part> <argument>, or messages broker
int main(int argc, char** argv)
{
	using namespace messages;
	if (argc == 2 && std::strcmp(argv[1], "broker") == 0) {
		broker::serve();
	}
	if (argc == 2 && std::strcmp(argv[1], "done") == 0) { // it needed the others, so they have
		broker::line("messages: all have ended\n");
		return 0;
	}
	static constexpr struct {
		const char* name;
		Part part;
	} kParts[] = {{"ask-server", kAskServer},       {"ask-client", kAskClient},
	              {"script-server", kScriptServer}, {"script-client", kScriptClient},
	              {"grant-server", kGrantServer},   {"grant-client", kGrantClient},
	              {"many-server", kManyServer},     {"many-client", kManyClient},
	              {"order-server", kOrderServer},   {"order-client", kOrderClient}};
	for (const auto& p : kParts) {
		if (argc == 3 && std::strcmp(argv[1], p.name) == 0) {
			const uint64 words[] = {broker::badge(), p.part, std::strtoull(argv[2], nullptr, 10)};
			const int code = team_main(words);
			broker::line("messages: %s: selftest=ok\n", p.name);
			std::_Exit(code); // its loopers are still there
		}
	}
	broker::line("messages: which part?\n");
	return 2;
}
