// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The answering side of ring.cpp: it makes its half, trades it for the other in one call, and
// answers every message until the other side lets go of its bell.
#include "loader.hpp"
#include "ringside.hpp"

using namespace p1;

const char* const p1::kProgram = "ringpeer";

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 /*others*/)
{
	g_start = start;
	g_support = support;
	const kaos_handle_t door = child_words()[kDoor];
	Side s;
	kaos_handle_t give[2];
	s.make(give);
	auto* const m = reinterpret_cast<volatile u64*>(start->msg_page);
	m[0] = give[0];
	m[1] = give[1];
	const kaos_sysret r = call_short(KAOS_SYS_IPC_CALL, door, 0, kaos_meta(2, 2));
	if (r.status != KAOS_OK || kaos_meta_recv_caps(r.r2) != 2) {
		give_up("no other half");
	}
	s.take(m[0], m[1]);
	close(give[0]); // the other side has the only one now
	close(give[1]);
	close(door);
	check(s.answer() == kMessages, "messages lost");
	// Its signal went before its bell did.
	check(call(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, s.ringer).status == KAOS_DEAD,
	      "a ring of a side that has gone");
	s.end();
	close(s.ringer); // the last: the other side is told
	for (const kaos_handle_t h : {start->sched, start->thread, start->domain}) {
		close(h); // else the domain keeps itself
	}
	exit(g_bad != 0 ? 1 : 0);
}
