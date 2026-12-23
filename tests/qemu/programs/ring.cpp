// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `ring.pingpong` (LLD-02.9 §8.3): a pair of rings over sealed memories between two domains, a
// doorbell each way. This side asks, first one message at a time and then as many as fit; every
// answer comes, once and in order. Both sleep only in a wait set. Each then sees the other's end.
#include "loader.hpp"
#include "ringside.hpp"

using namespace p1;

const char* const p1::kProgram = "ring";

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 /*others*/)
{
	g_start = start;
	g_support = support;
	Loader l;
	if (!l.open()) {
		give_up("no image");
	}
	const kaos_sysret door = call(KAOS_SYS_ENDPOINT_CREATE, 0);
	Child c;
	if (door.status != KAOS_OK || l.load("system/test/ringpeer", KAOS_AUTH_LOG, c) != nullptr) {
		give_up("no peer");
	}
	c.start->word[kDoor] = Loader::grant(c, door.r1, KAOS_RIGHT_CALL);
	Side s;
	kaos_handle_t give[2];
	s.make(give);
	check(Loader::start(c, KAOS_INIT_PRIORITY, true), "the peer did not start");
	const kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, door.r1, 0);
	auto* const m = reinterpret_cast<volatile u64*>(start->msg_page);
	if (r.status != KAOS_OK || kaos_meta_recv_caps(r.r2) != 2) {
		give_up("no other half");
	}
	s.take(m[0], m[1]);
	m[0] = give[0];
	m[1] = give[1];
	check(call(KAOS_SYS_IPC_REPLY, r.r4, 0, kaos_meta(2, 2)).status == KAOS_OK, "the trade");
	close(give[0]);
	close(give[1]);
	close(door.r1);
	const u64 answered = s.ask(kMessages, kAlone);
	check(answered == kMessages && !s.peer_gone, "answers lost");
	check(s.sleeps != 0 && s.rings != 0, "it never slept, or never rang");
	// This side's end, its signal first; then the other's.
	check(call(KAOS_SYS_CAP_CLOSE, s.signal, KAOS_CAP_CLOSE_DESTROY).status == KAOS_OK,
	      "the signal's end");
	s.signal = 0;
	close(s.ringer);
	while (!s.peer_gone && g_bad == 0) {
		s.sleep(); // first the signal's own last event
	}
	check(Loader::finish(c) == 0, "the peer found something wrong");
	s.end();
	Line() << "ring: messages=" << answered << " slept=" << (s.sleeps != 0 ? "yes" : "no")
	       << " selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	exit(g_bad);
}
