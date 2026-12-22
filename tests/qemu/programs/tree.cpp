// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A tree of domains killed at its root (LLD-02.3 §8.3): 50 children with 10 000 objects between
// them. domain_info says of each that it was reaped, and the system's free frames come back; so do
// the objects, or their arenas could not hold another round's. One memory of the root's is kept by
// a domain beside the tree, and outlives it.
#include "tree.hpp"

#include "loader.hpp"

using namespace p1;

const char* const p1::kProgram = "tree";

namespace {

constexpr u32 kRounds = 3;

template <class Done> bool within(u32 seconds, Done done)
{
	const u64 end = now() + seconds * u64{g_support->timebase_hz};
	while (!done()) {
		if (now() > end) {
			return false;
		}
		yield();
	}
	return true;
}
kaos_domain_info info(kaos_handle_t domain)
{
	kaos_domain_info i{};
	check(call(KAOS_SYS_DOMAIN_INFO, domain, reinterpret_cast<u64>(&i)).status == KAOS_OK,
	      "domain_info");
	return i;
}
// The system's free frames, as counted from now on: core 0 does that four times a second, while it
// has something to do.
u64 frames_free()
{
	const u64 before = kaos_support_mem(g_support).counted_ns;
	check(within(5, [&] { return kaos_support_mem(g_support).counted_ns != before; }),
	      "nobody counts frames");
	return kaos_support_mem(g_support).frames_free;
}
bool dead(kaos_handle_t domain, std::int64_t code)
{
	const kaos_domain_info i = info(domain);
	check(i.state != KAOS_DOMAIN_DEAD || (i.exit_code == code && i.live_threads == 0),
	      "a dead domain's code");
	return i.state == KAOS_DOMAIN_DEAD;
}

void run_round(Loader& l, std::int64_t code)
{
	const kaos_handle_t report = call(KAOS_SYS_ENDPOINT_CREATE, 0).r1;
	const kaos_handle_t beside = call(KAOS_SYS_DOMAIN_CREATE, 0).r1;
	Child root;
	if (l.load("system/test/treepeer", KAOS_AUTH_LOG, root) != nullptr) {
		give_up("no root");
	}
	root.start->word[kReport] = Loader::grant(root, report, KAOS_RIGHT_CALL);
	check(Loader::start(root, KAOS_INIT_PRIORITY, true), "the root did not start");
	auto* const m = reinterpret_cast<volatile u64*>(g_start->msg_page);
	kaos_handle_t child[kChildren], token = 0;
	u32 children = 0;
	while (token == 0) {
		const kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, report);
		if (r.status != KAOS_OK || r.r1 > kDone) {
			give_up("no report");
		}
		const u32 n = kaos_meta_recv_caps(r.r2);
		if (r.r1 == kDone) {
			token = r.r4;
			break;
		}
		for (u32 i = 0; i < n; i++) {
			const kaos_handle_t h = m[i];
			if (r.r1 == kMemory) {
				check(call(KAOS_SYS_CAP_COPY, h, KAOS_RIGHTS_COMMON, beside).status == KAOS_OK,
				      "the domain beside");
				close(h);
			} else if (children < kChildren) {
				child[children++] = h;
			}
		}
		check(call(KAOS_SYS_IPC_REPLY, r.r4).status == KAOS_OK, "an answer");
	}
	check(children == kChildren, "children missing");
	const u64 full = frames_free();
	check(call(KAOS_SYS_DOMAIN_KILL, root.domain, u64(code)).status == KAOS_OK, "domain_kill");
	if (!within(5, [&] { return dead(root.domain, code); })) {
		give_up("the root was not reaped");
	}
	for (u32 i = 0; i < children; i++) { // before their parent, all of them
		check(dead(child[i], code), "a child that outlived its parent");
		check(info(child[i]).frames_used == 0, "a dead child has frames");
		close(child[i]);
	}
	check(call(KAOS_SYS_IPC_REPLY, token).status == KAOS_REVOKED, "a reply to the dead");
	check(Loader::finish(root) == code, "the root's code");
	const u64 theirs = u64{kChildren} * kMemories / 10 * 2; // the eager ones'
	check(within(5, [&] { return frames_free() > full + theirs; }), "the children's frames");
	// What the domain beside has is the last thing of the tree.
	check(call(KAOS_SYS_DOMAIN_KILL, beside, 0).status == KAOS_OK, "the domain beside");
	check(within(5, [&] { return dead(beside, 0); }), "the domain beside was not reaped");
	close(beside);
	close(report);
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
	u64 frames = 0;
	for (u32 round = 0; round < kRounds; round++) {
		run_round(l, 100 + round);
		if (round == 0) { // the arenas and this program's tables have what they grow to
			(void)frames_free();
			frames = frames_free();
			continue;
		}
		check(within(10, [&] { return frames_free() + 8 >= frames; }),
		      "the tree's frames did not come back");
	}
	Line() << "tree: rounds=" << kRounds << " children=" << kChildren
	       << " objects=10000 selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	exit(g_bad);
}
