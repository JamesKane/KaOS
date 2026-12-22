// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The server of `trips`: each call's message comes back as it was.
#include "trippeer.hpp"

#include "loader.hpp"

using namespace p1;

const char* const p1::kProgram = "trippeer";

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 /*others*/)
{
	g_start = start;
	g_support = support;
	const u64 door = child_words()[kDoor];
	const auto* const m = reinterpret_cast<const volatile u64*>(start->msg_page);
	kaos_handle_t kept[3 * kBatch];
	u32 n = 0;
	kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, door);
	while (r.status == KAOS_OK) {
		const u32 words = kaos_meta_words(r.r2), caps = kaos_meta_recv_caps(r.r2);
		for (u32 i = 0; i < caps && n < 3 * kBatch; i++) {
			kept[n++] = m[words - caps + i];
		}
		if (r.r1 == kClose) {
			while (n != 0) {
				close(kept[--n]);
			}
		} else if (r.r1 == kEnd) {
			check(call(KAOS_SYS_IPC_REPLY, r.r4, kEnd).status == KAOS_OK, "the last answer");
			exit(g_bad);
		}
		r = call_short(KAOS_SYS_IPC_REPLY_RECV, r.r4, r.r1, kaos_meta(words, caps), door);
	}
	check(false, "a receive");
	exit(1);
}
