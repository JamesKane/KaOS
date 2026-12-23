// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The second program of demo.cpp.
#include "demo.hpp"
#include "loader.hpp"
#include "ringside.hpp"

using namespace p1;

const char* const p1::kProgram = "demopeer";

namespace {

volatile u64* msg()
{
	return reinterpret_cast<volatile u64*>(g_start->msg_page);
}

void rings(kaos_handle_t door)
{
	Side s;
	kaos_handle_t give[2];
	s.make(give);
	msg()[0] = give[0];
	msg()[1] = give[1];
	const kaos_sysret r = call_short(KAOS_SYS_IPC_CALL, door, 0, kaos_meta(2, 2));
	if (r.status != KAOS_OK || kaos_meta_recv_caps(r.r2) != 2) {
		give_up("no other half");
	}
	s.take(msg()[0], msg()[1]);
	close(give[0]);
	close(give[1]);
	check(s.answer() == kMessages, "messages lost");
	s.end();
	close(s.ringer);
}

void serve(kaos_handle_t service)
{
	kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, service);
	while (r.status == KAOS_OK && r.r1 != kLeave) {
		u64 sum = 0;
		if (r.r1 == kAdd) {
			for (u32 i = 0; i < kaos_meta_words(r.r2); i++) {
				sum += msg()[i];
			}
		} else {
			const u64 ns = msg()[0], t0 = now();
			while (kaos_ticks_to_ns(g_support, now() - t0) < ns) {
			}
		}
		r = call_short(KAOS_SYS_IPC_REPLY_RECV, r.r4, sum, 0, service);
	}
	check(call(KAOS_SYS_IPC_REPLY, r.r4).status == KAOS_OK, "the last answer");
}

} // namespace

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 /*others*/)
{
	g_start = start;
	g_support = support;
	rings(child_words()[kDoor]);
	check(*reinterpret_cast<volatile u64*>(kHole) == kGift, "the page it was given");
	serve(child_words()[kService]);
	if (g_bad != 0) {
		exit(g_bad);
	}
	*reinterpret_cast<volatile u64*>(kHole + kPage) = 1;
	give_up("the domain lives");
}
