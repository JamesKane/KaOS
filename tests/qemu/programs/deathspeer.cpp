// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Those who die in deaths.cpp, and those who call them.
#include "deaths.hpp"
#include "loader.hpp"

using namespace p1;

const char* const p1::kProgram = "deathspeer";

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 /*others*/)
{
	g_start = start;
	g_support = support;
	const u64* const word = child_words();
	switch (Part(word[kPart])) {
	case Part::Client:
		exit(call_short(KAOS_SYS_IPC_CALL, word[kService], 1).status);
	case Part::Server: {
		const kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, word[kService]);
		(void)call_short(KAOS_SYS_IPC_CALL, word[kReady], r.status);
		give_up("the server lives");
	}
	case Part::Filler:
		break;
	}
	Side s;
	kaos_handle_t give[2];
	s.make(give);
	auto* const m = reinterpret_cast<volatile u64*>(start->msg_page);
	m[0] = give[0];
	m[1] = give[1];
	const kaos_sysret r = call_short(KAOS_SYS_IPC_CALL, word[kDoor], 0, kaos_meta(2, 2));
	if (r.status != KAOS_OK || kaos_meta_recv_caps(r.r2) != 2) {
		give_up("no other half");
	}
	s.take(m[0], m[1]);
	close(give[0]);
	close(give[1]);
	Out out = s.out();
	for (u64 i = 0; i < kSlots; i++) {
		const Message q{i, question(i)};
		out.put(i, &q);
	}
	if (out.publish(kSlots)) {
		s.ring();
	}
	const kaos_sysret never = call(KAOS_SYS_SIGNAL_CREATE);
	(void)call(KAOS_SYS_SIGNAL_WAIT, never.r1, 1);
	give_up("the filler lives");
}
