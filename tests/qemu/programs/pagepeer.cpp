// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A client of the pager, one of several with the same memory: it reads every page in an order of
// its own and writes its word of each, has calls copy from and to pages that are not there yet,
// and finds its words again at the end. Another touches the page the pager refuses.
#include "pagepeer.hpp"

#include "loader.hpp"

#include <kaos/abi/structs.h>

using namespace p1;

const char* const p1::kProgram = "pagepeer";

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 /*others*/)
{
	g_start = start;
	g_support = support;
	const u64 me = child_words()[kWho], done = child_words()[kDone];
	const auto info_to = [&](u64 page) {
		return call(KAOS_SYS_THREAD_INFO, start->thread,
		            reinterpret_cast<u64>(paged(page)) + kPage / 2)
		    .status;
	};
	const auto let_go = [&] { // else the domain keeps itself, and the memory with it
		for (const kaos_handle_t h :
		     {kaos_handle_t(done), start->sched, start->thread, start->domain}) {
			close(h);
		}
	};
	if (child_words()[kWhat] == kRefusedOne) {
		check(info_to(kServed) == KAOS_BAD_ADDRESS, "a call's copy to a page refused");
		let_go();
		if (g_bad == 0) {
			(void)*paged(kServed); // a bus fault, which ends this program
		}
		exit(1);
	}
	bool same = true;
	for (u64 i = 0; i < kServed; i++) {
		const u64 page = (i * (2 * me + 5) + me * 11) % kServed;
		if (i % 8 == me) { // the first to touch it may be the kernel
			check(info_to(page) == KAOS_OK, "a call's copy to a page to be brought");
		}
		same = same && paged(page)[0] == content(page, 0) &&
		       paged(page)[kPage / 8 - 1] == content(page, kPage / 8 - 1);
		paged(page)[kFirstOwn + me] = content(page, me) + 1;
	}
	check(same, "a page's contents");
	same = true;
	for (u64 page = 0; page < kServed; page++) {
		same = same && paged(page)[kFirstOwn + me] == content(page, me) + 1;
	}
	check(same, "a word written was lost");
	check(call_short(KAOS_SYS_IPC_CALL, done).status == KAOS_OK, "the last call");
	let_go();
	exit(g_bad != 0 ? 1 : 0);
}
