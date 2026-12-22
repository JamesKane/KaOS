// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The other domain of addr.cpp: it maps the memory at an address of its own and takes its turns.
#include "addrpeer.hpp"

#include "loader.hpp"

using namespace p1;

const char* const p1::kProgram = "addrpeer";

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 /*others*/)
{
	g_start = start;
	g_support = support;
	const kaos_handle_t shared = child_words()[kShared];
	const u64 at = map(shared, 1, 1, kReadWrite); // its second page only
	if (at == 0) {
		give_up("no memory");
	}
	take_turns(reinterpret_cast<u32*>(at) + kTurn, 1, u32(child_words()[kRounds]));
	for (const kaos_handle_t h : {shared, start->sched, start->thread, start->domain}) {
		close(h); // else the domain keeps itself
	}
	exit(g_bad != 0 ? 1 : 0);
}
