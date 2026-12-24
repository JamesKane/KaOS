// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Paged memory (LLD-02.4 §4.17 to §4.19): this program is the pager of one that a client on each
// core uses, supplies each page when it is asked for, and refuses one. Its own touch of the memory
// is a bus fault. The memory's end is told as its session's, and every frame comes back. Before
// that it scans and discards a memory of its own, with the hardware's entries.
#include "loader.hpp"
#include "pagepeer.hpp"

#include <kaos/abi/ipc.h>
#include <kaos/abi/rights.h>

using namespace p1;

const char* const p1::kProgram = "pager";

namespace {

constexpr u32 kMaxPeers = 4;
constexpr u64 kTables = 8; // the page tables of addresses used stay
constexpr u64 kSession = 0xFA6E;

u32 g_asked, g_filled;

kaos_handle_t create(u64 pages, u64 flags, u64 pager)
{
	const kaos_sysret m = call(KAOS_SYS_MEM_CREATE, pages, flags, 0, pager);
	check(m.status == KAOS_OK, "mem_create");
	return m.r1;
}
u32 supply(kaos_handle_t to, u64 first, kaos_handle_t from, u64 from_first, u64 pages)
{
	const kaos_sysret r =
	    call(KAOS_SYS_MEM, KAOS_MEM_OP_SUPPLY, to, first, from, from_first, pages);
	check(r.status == KAOS_OK, "a supply");
	return u32(r.r1);
}
u64 marks(kaos_handle_t of, u64 what)
{
	u64 bits = ~u64{0};
	const kaos_sysret r =
	    call(KAOS_SYS_MEM, KAOS_MEM_OP_SCAN, of, 0, kServed, what, reinterpret_cast<u64>(&bits));
	check(r.status == KAOS_OK && r.r1 == kServed && r.r2 != 0, "a scan");
	return bits;
}
// §4.19 on the machine's own entries: a store is seen once and again after each scan that
// cleared, a use likewise, and only clean pages are discarded.
void scans(kaos_handle_t whole)
{
	constexpr u64 kD = KAOS_MEM_SCAN_DIRTY, kA = KAOS_MEM_SCAN_ACCESSED,
	              kClear = KAOS_MEM_SCAN_CLEAR;
	const u64 at = map(whole, 0, kServed, kReadWrite);
	auto* const word = reinterpret_cast<volatile u64*>(at);
	const auto of = [](u64 page) { return page * (kPage / 8); };
	(void)marks(whole, kA | kClear);
	check(marks(whole, kA) == 0 && marks(whole, kD) == 0, "marks before any use");
	check(word[of(3)] == content(3, 0), "a page of its own");
	word[of(5) + 1] = 77;
	check(marks(whole, kA) == 0x28 && marks(whole, kD) == 0x20, "a use and a store");
	check(marks(whole, kD | kClear) == 0x20 && marks(whole, kD) == 0, "a scan that clears");
	word[of(5) + 2] = 78; // its entry was writable
	word[of(7)] = 79;
	check(marks(whole, kD) == 0xA0, "a store after a scan that cleared");
	check(marks(whole, kA | kClear) == 0xA8 && marks(whole, kA) == 0, "a scan that clears uses");
	check(word[of(5) + 1] == 77 && word[of(5) + 2] == 78, "what was stored");
	check(marks(whole, kA) == 0x20, "a use after a scan that cleared");
	const kaos_sysret gone = call(KAOS_SYS_MEM, KAOS_MEM_OP_DISCARD, whole, 0, kServed);
	check(gone.status == KAOS_OK && gone.r1 == kServed - 2 && gone.r2 == 2, "a discard");
	check(word[of(7)] == 79 && word[of(5) + 1] == 77, "a dirty page was discarded");
	check(!survives(try_load, at + 3 * kPage), "a discarded page was still there");
	unmap(at, kServed);
}
Child peer(Loader& l, kaos_handle_t memory, kaos_handle_t e, u64 who, What what)
{
	Child c;
	if (l.load("system/test/pagepeer", KAOS_AUTH_LOG, c) != nullptr) {
		give_up("no client");
	}
	check(call(KAOS_SYS_VM_MAP, c.domain, memory, 0, kServed + 1, kPagedVa,
	           u64{kReadWrite} | KAOS_MAP_FIXED)
	              .status == KAOS_OK,
	      "the memory in a client");
	c.start->word[kDone] = Loader::grant(c, e, KAOS_RIGHT_CALL);
	c.start->word[kWho] = who;
	c.start->word[kWhat] = what;
	check(Loader::start(c, KAOS_INIT_PRIORITY, true), "a client did not start");
	return c;
}

// Until `clients` have made their last call, or `refusals` pages have been refused.
void serve(kaos_handle_t e, kaos_handle_t memory, kaos_handle_t source, u32 clients, u32 refusals)
{
	const auto* words = reinterpret_cast<volatile const u64*>(g_start->msg_page);
	while (clients + refusals != 0) {
		const kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, e);
		if (r.status != KAOS_OK) {
			give_up("the pager's receive");
		}
		u64 tag = KAOS_PAGE_RESUME;
		if (kaos_meta_from_kernel(r.r2) == 0) {
			clients--;
		} else {
			const u64 page = words[1];
			check(r.r1 == KAOS_KMSG_PAGE && r.r3 == kSession && page <= kServed && words[0] != 0 &&
			          words[2] <= KAOS_KMSG_PAGE_WRITE,
			      "a request for a page");
			g_asked++;
			if (page == kServed) {
				tag = 1;
				refusals--;
			} else if (g_asked % 5 != 0) { // else as if it had come: it is asked for again
				g_filled += supply(memory, page, source, page, 1);
			}
		}
		check(call(KAOS_SYS_IPC_REPLY, r.r4, tag).status == KAOS_OK, "the pager's reply");
	}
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
	const u64 frames = frames_used();
	const kaos_handle_t e = call(KAOS_SYS_ENDPOINT_CREATE).r1;
	const kaos_handle_t session = call(KAOS_SYS_BADGE_MINT, e, kSession).r1;
	const kaos_handle_t source = create(kServed, 0, 0);
	const u64 at = map(source, 0, kServed, kReadWrite);
	for (u64 i = 0; i < kServed * kPage / 8; i++) {
		reinterpret_cast<u64*>(at)[i] = content(i / (kPage / 8), i % (kPage / 8));
	}
	unmap(at, kServed);
	const kaos_handle_t memory = create(kServed + 1, KAOS_MEM_PAGED, session);
	close(session); // the memory keeps it
	// All at once is a supply like any other: into another memory of the same session.
	const kaos_handle_t whole = create(kServed, KAOS_MEM_PAGED, e);
	check(supply(whole, 0, source, 0, kServed) == kServed && supply(whole, 0, source, 0, 9) == 0,
	      "a supply of the whole");
	const u64 mine = map(whole, 0, kServed, KAOS_PROT_READ);
	check(reinterpret_cast<volatile const u64*>(mine)[kServed * kPage / 8 - 1] ==
	          content(kServed - 1, kPage / 8 - 1),
	      "what was supplied");
	unmap(mine, kServed);
	scans(whole);
	close(whole);
	const u64 own = map(memory, 0, 1, KAOS_PROT_READ);
	check(!survives(try_load, own), "a pager got a page of its own memory");
	unmap(own, 1);

	const u32 peers = support->cores_online < kMaxPeers ? support->cores_online : kMaxPeers;
	Child c[kMaxPeers];
	for (u32 i = 0; i < peers; i++) {
		c[i] = peer(l, memory, e, i, kReader);
	}
	serve(e, memory, source, peers, 0);
	for (u32 i = 0; i < peers; i++) {
		check(Loader::finish(c[i]) == 0, "a client found something wrong");
	}
	check(g_filled == kServed, "a page was filled twice, or not");
	Child refused = peer(l, memory, e, 0, kRefusedOne);
	serve(e, memory, source, 0, 2); // its call, and its own touch
	check(u64(Loader::finish(refused)) == KAOS_EXIT_FAULT, "a page refused is a bus fault");
	close(memory);
	close(source);
	// The last mapping of the memory goes with the last client's record, on a reclaim thread.
	const u64 end = now() + 10 * support->timebase_hz;
	kaos_sysret told{KAOS_WOULD_BLOCK, 0, 0, 0, 0};
	while (told.status == KAOS_WOULD_BLOCK && now() < end) {
		yield();
		told = call_short(KAOS_SYS_IPC_RECV, e, 1);
	}
	check(told.status == KAOS_OK && told.r1 == KAOS_KMSG_BADGE_GONE && told.r3 == kSession,
	      "the memory's end");
	close(e);
	while (frames_used() > frames + kTables && now() < end) {
		yield();
	}
	check(frames_used() <= frames + kTables, "frames were kept");
	Line() << "pager: clients=" << peers << " pages=" << g_filled
	       << " asked=" << (g_asked >= kServed ? "enough" : "too few")
	       << " selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	exit(g_bad);
}
