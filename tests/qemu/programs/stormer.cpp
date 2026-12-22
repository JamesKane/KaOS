// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A child of `storm`: writes a word of its own in every page of the memory it was given, each a
// fault, then reads them all. Exits with the ticks the faults took, or 0 if a page was wrong.
#include "loader.hpp"

using namespace p1;

const char* const p1::kProgram = "stormer";

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 /*others*/)
{
	g_start = start;
	g_support = support;
	const u64 at = child_words()[0], pages = child_words()[1], me = child_words()[2];
	const auto word = [&](u64 page) {
		return reinterpret_cast<volatile u64*>(at + page * kPage + page % (kPage / 8) * 8);
	};
	const u64 began = now();
	for (u64 i = 0; i < pages; i++) {
		*word(i) = me << 32 | i;
	}
	const u64 took = now() - began;
	u64 wrong = 0;
	for (u64 i = 0; i < pages; i++) {
		wrong += u64{*word(i) != (me << 32 | i)};
	}
	check(wrong == 0, "a page was lost");
	for (const kaos_handle_t h : {start->sched, start->thread, start->domain}) {
		close(h); // else its domain keeps itself
	}
	exit(g_bad != 0 ? 0 : took);
}
