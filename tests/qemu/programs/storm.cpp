// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The fault storm (LLD-02.4 §8.3): one domain fills 64 MiB by faults, then four do at once. The
// memories are this program's, so their pages and index nodes are counted in its domain: all that
// were touched while they last, and none after them. Says how long the faults took, alone and
// together.
#include "loader.hpp"

#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>

using namespace p1;

const char* const p1::kProgram = "storm";

namespace {

constexpr u32 kDomains = 4;
constexpr u64 kPages = (u64{64} << 20) / kPage, kVa = 0x5000'0000;
constexpr u64 kNodes = kPages / 512 + 1; // two levels
constexpr u64 kOwn = 8;                  // at most: this program's own page tables, which stay

// `n` children at once. The ticks of the slowest. `before`: this program's frames when it had no
// child yet; an earlier one's may still be on their way back.
u64 fill(Loader& l, u32 n, u64 before)
{
	kaos_handle_t memory[kDomains]{};
	Child c[kDomains];
	for (u32 i = 0; i < n; i++) {
		if (l.load("system/test/stormer", KAOS_AUTH_LOG, c[i]) != nullptr) {
			give_up("no child");
		}
		memory[i] = call(KAOS_SYS_MEM_CREATE, kPages).r1;
		check(call(KAOS_SYS_VM_MAP, c[i].domain, memory[i], 0, kPages, kVa,
		           u64{kReadWrite} | KAOS_MAP_FIXED)
		              .status == KAOS_OK,
		      "a child's memory");
		c[i].start->word[0] = kVa;
		c[i].start->word[1] = kPages;
		c[i].start->word[2] = i + 1;
	}
	for (u32 i = 0; i < n; i++) {
		check(Loader::start(c[i], KAOS_INIT_PRIORITY, true), "a child did not start");
	}
	u64 slowest = 0;
	for (u32 i = 0; i < n; i++) {
		const std::int64_t took = Loader::finish(c[i]);
		check(took > 0, "a child found something wrong");
		slowest = u64(took) > slowest ? u64(took) : slowest;
	}
	// The children's own frames go on the reclaim threads: 10 s for that.
	const u64 end = now() + 10 * u64{g_support->timebase_hz}, held = n * (kPages + kNodes);
	while (frames_used() > before + held + kOwn && now() < end) {
		yield();
	}
	const u64 with = frames_used();
	check(with >= before + held && with <= before + held + kOwn, "the pages touched are not there");
	for (u32 i = 0; i < n; i++) {
		close(memory[i]);
	}
	while (frames_used() > before + kOwn && now() < end) {
		yield();
	}
	const u64 after = frames_used();
	check(after >= before && after <= before + kOwn, "the pages did not come back");
	return slowest;
}

} // namespace

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 /*others*/)
{
	g_start = start;
	g_support = support;
	Loader l;
	if (!l.open()) {
		give_up("no image");
	}
	const u64 before = frames_used();
	const u64 us = support->timebase_hz / 1'000'000;
	const u64 alone = fill(l, 1, before), together = fill(l, kDomains, before);
	Line() << "storm: domains=" << kDomains << " pages=" << kPages << " alone_us=" << alone / us
	       << " together_us=" << together / us << " selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	exit(g_bad);
}
