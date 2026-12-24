// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Messages between teams (LLD-04.2 §8, LLD-04.3 §8): libbe's transport in several domains on the
// real kernel core. The test stands in for the registrar: it hands badges on. The teams are
// messages.cpp.
#include "h3_test.hpp"
#include "programs/messages.hpp"

#include <kaos/abi/calls.h>
#include <kaos/abi/ipc.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/status.h>
#include <kaos/abi/syscall.h>
#include <map>
#include <vector>

using namespace kaos::hosttest;
using namespace messages;
using std::uint64_t;

namespace {

struct Member {
	uint64_t part;
	uint64_t argument = 0;
	bool stays = false; // it ends when the others have
};

kaos_sysret sys(uint64_t number, uint64_t a0 = 0, uint64_t a1 = 0, uint64_t a2 = 0, uint64_t a3 = 0)
{
	return kaos_syscall(number, a0, a1, a2, a3, 0, 0);
}

// Everybody's introductions, until the last one has ended.
bool introduce(kaos_handle_t endpoint, uint64_t* words, size_t members)
{
	std::map<uint64_t, kaos_handle_t> badges;
	std::multimap<uint64_t, uint64_t> asked; // key: token
	const auto give = [&](uint64_t token, kaos_handle_t badge) {
		words[0] = badge;
		(void)sys(KAOS_SYS_IPC_REPLY, token, 0, kaos_meta(1, 1));
	};
	while (members != 0) {
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_RECV, endpoint, 0, 0, 0, 0);
		if (r.status != KAOS_OK) {
			return false;
		}
		if (kaos_meta_from_kernel(r.r2) != 0) {
			members--;
			continue;
		}
		const uint64_t key = words[0];
		if (r.r1 == kFailed) {
			return false;
		}
		if (r.r1 == kForget) {
			(void)sys(KAOS_SYS_CAP_CLOSE, badges[key]);
			badges.erase(key);
			(void)sys(KAOS_SYS_IPC_REPLY, r.r4, 0, 0);
		} else if (r.r1 == kPut) {
			const kaos_handle_t badge = words[1];
			badges[key] = badge;
			(void)sys(KAOS_SYS_IPC_REPLY, r.r4, 0, 0);
			for (auto [at, end] = asked.equal_range(key); at != end; at = asked.erase(at)) {
				give(at->second, badge);
			}
		} else if (const auto known = badges.find(key); known != badges.end()) {
			give(r.r4, known->second);
		} else {
			asked.emplace(key, r.r4);
		}
	}
	return true;
}

// The program is the control's, if this is one.
void play(kaos::ktest::Context& kt_, const std::vector<Member>& cast,
          const char* program = "messages", uint64_t ram_mib = 512)
{
	Options o;
	o.echo = env("KAOS_H3_ECHO") != nullptr;
	o.ram = ram_mib << 20;
	const char* const control = env("KAOS_H3_FLAW");
	const std::string name =
	    control == nullptr ? std::string(program) : std::string("messages-") + control;
	o.wall_limit = control != nullptr ? 30'000'000'000 : 120'000'000'000;
	SysHost s(o);
	std::vector<Team> teams;
	size_t end = 0;
	for (const Member& m : cast) {
		end += m.stays ? 0 : 1;
	}
	bool all = false;
	s.enter([&] {
		const kaos_handle_t endpoint = sys(KAOS_SYS_ENDPOINT_CREATE, 256).r1;
		for (size_t i = 0; i < cast.size(); i++) {
			const kaos_handle_t badge = sys(KAOS_SYS_BADGE_MINT, endpoint, i + 1).r1;
			StartSet set;
			set.authorities = KAOS_AUTH_LOG;
			set.handles = {{badge, uint32_t{KAOS_RIGHT_GRANT} | KAOS_RIGHT_CALL}};
			set.words = {cast[i].part, cast[i].argument};
			teams.push_back(s.start(name, set));
			(void)sys(KAOS_SYS_CAP_CLOSE, badge);
		}
		all = introduce(endpoint, reinterpret_cast<uint64_t*>(s.start_info()->msg_page), end);
	});
	std::printf("%s", s.log().c_str());
	CHECK_MSG(all, "a team has failed");
	for (size_t i = 0; i < teams.size(); i++) {
		if (cast[i].stays || !all) {
			s.kill(teams[i]);
			(void)s.wait(teams[i]);
		} else {
			CHECK(s.wait(teams[i]).code == 0);
		}
	}
	CHECK(fine(s));
}

} // namespace

KTEST_CASE(conn, ask)
{
	play(kt_, {{kAskServer}, {kAskClient, 0}});
	play(kt_, {{kAskServer}, {kAskClient, 1}});
}
KTEST_CASE(conn, death)
{
	for (const uint64_t how : {0, 1}) {
		play(kt_, {{kDeathServer, how}, {kDeathClient, 0}});
		play(kt_, {{kDeathServer, how}, {kDeathClient, 1}});
	}
	for (int i = 0; i < 10; i++) {
		play(kt_, {{kDeathServer, 2}, {kDeathClient, 2 + uint64_t(i % 2)}});
	}
}
KTEST_CASE(conn, order)
{
	play(kt_, {{kOrderServer, 3}, {kOrderClient, 0}, {kOrderClient, 1}, {kOrderClient, 3}});
}
KTEST_CASE(conn, order_contended) // two threads of a team that never rest
{
	play(kt_, {{kOrderServer, 1}, {kOrderClient, 2}});
}
KTEST_CASE(conn, order_taken_back) // each looper keeps one connection only
{
	play(kt_, {{kOrderServer, 3}, {kOrderClient, 0}, {kOrderClient, 1}, {kOrderClient, 3}},
	     "messages-soft");
}
KTEST_CASE(conn, last_words)
{
	play(kt_, {{kWordsServer}, {kWordsClient, 0}});
	play(kt_, {{kWordsServer}, {kWordsClient, 1}});
}
KTEST_CASE(conn, hung_peer)
{
	play(kt_, {{kHung, 0, true}, {kHungClient}});
}
KTEST_CASE(conn, hostile_asker)
{
	play(kt_, {{kQuickServer}, {kDeafAsker}});
}
KTEST_CASE(conn, caps)
{
	play(kt_, {{kCapsServer}, {kCapsFiller}, {kCapsClient}});
}
KTEST_CASE(conn, capacity)
{
	play(kt_, {{kFullServer, 0}, {kFullClient, 0}});
	play(kt_, {{kFullServer, 1}, {kFullClient, 1}}, "messages", 1024);
}
KTEST_CASE(conn, memory)
{
	play(kt_, {{kManyServer}, {kManyClient, 0}});
}
KTEST_CASE(conn, limits)
{
	play(kt_, {{kManyServer}, {kManyClient, 1}});
}
KTEST_CASE(conn, fuzz_sender)
{
	play(kt_, {{kFuzzServer}, {kFuzzSender, 0}, {kFuzzSender, 1}, {kFuzzEnd, 2}});
}
KTEST_CASE(conn, fuzz_receiver)
{
	for (const uint64_t seed : {1, 2, 3, 4}) {
		play(kt_, {{kFuzzReceiver, seed, true}, {kFuzzClient}});
	}
}
KTEST_CASE(script, allowed)
{
	play(kt_, {{kScriptServer}, {kScriptClient}});
}
KTEST_CASE(grant, all)
{
	play(kt_, {{kGrantServer}, {kGrantClient}});
}
