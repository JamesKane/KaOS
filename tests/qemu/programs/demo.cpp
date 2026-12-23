// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// P1's demonstration (charter §9): a first program that makes calls, rings and faults across
// domains. It loads a second program into a domain of its own and trades halves of a pair of rings
// with it in a call; 10,000 messages go round. It serves the other's page fault, and lets it go on.
// It calls the other's service, whose work is on the other's budget (Athanor's K.48). The other's
// last fault ends it. Then the program turns the machine off.
#include "demo.hpp"

#include "loader.hpp"
#include "ringside.hpp"

using namespace p1;

const char* const p1::kProgram = "demo";

namespace {

constexpr u64 kFaults = 0xFA; // the badge that the peer's faults come with
constexpr u64 kMs = 1'000'000, kBudget = 2'000 * kMs, kPeriod = 10'000 * kMs;
constexpr u64 kAdds = 1000, kWorks = 20;

volatile u64* msg()
{
	return reinterpret_cast<volatile u64*>(g_start->msg_page);
}

// The next fault of the peer: a store or a load at `address`. The token to answer it with.
kaos_handle_t fault(kaos_handle_t door, u64 address)
{
	const kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, door);
	if (r.status != KAOS_OK || r.r1 != KAOS_KMSG_FAULT || r.r3 != kFaults ||
	    msg()[KAOS_FAULT_W_KIND] != KAOS_FAULT_UNMAPPED || msg()[KAOS_FAULT_W_ADDRESS] != address) {
		give_up("not the peer's fault");
	}
	return r.r4;
}

void budget(kaos_handle_t sched)
{
	kaos_sched_config c{};
	c.kind = KAOS_SCHED_FIXED;
	c.priority = KAOS_INIT_PRIORITY;
	c.budget_ns = kBudget;
	c.period_ns = kPeriod;
	check(call(KAOS_SYS_SCHED, KAOS_SCHED_OP_CONFIGURE, sched, reinterpret_cast<u64>(&c)).status ==
	          KAOS_OK,
	      "a budget");
}
u64 left(kaos_handle_t sched)
{
	kaos_sched_config c{};
	const kaos_sysret r =
	    call(KAOS_SYS_SCHED, KAOS_SCHED_OP_INFO, sched, reinterpret_cast<u64>(&c));
	check(r.status == KAOS_OK, "what is left of a budget");
	return r.r1;
}

u64 rings(kaos_handle_t door)
{
	Side s;
	kaos_handle_t give[2];
	s.make(give);
	const kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, door);
	if (r.status != KAOS_OK || kaos_meta_recv_caps(r.r2) != 2) {
		give_up("no other half");
	}
	s.take(msg()[0], msg()[1]);
	msg()[0] = give[0];
	msg()[1] = give[1];
	check(call(KAOS_SYS_IPC_REPLY, r.r4, 0, kaos_meta(2, 2)).status == KAOS_OK, "the trade");
	close(give[0]);
	close(give[1]);
	const u64 answered = s.ask(kMessages, 100);
	check(answered == kMessages, "answers lost");
	close(s.ringer); // the peer goes on
	s.end();
	return answered;
}

void faults(kaos_handle_t door, const Child& c)
{
	const kaos_handle_t token = fault(door, kHole);
	const kaos_handle_t page = call(KAOS_SYS_MEM_CREATE, 1).r1;
	const u64 here = map(page, 0, 1, kReadWrite);
	if (here == 0) {
		give_up("no page");
	}
	*reinterpret_cast<volatile u64*>(here) = kGift;
	check(call(KAOS_SYS_VM_MAP, c.domain, page, 0, 1, kHole, kReadWrite | u64{KAOS_MAP_FIXED})
	              .status == KAOS_OK,
	      "a page for the peer");
	unmap(here, 1);
	close(page);
	check(call(KAOS_SYS_IPC_REPLY, token, KAOS_VERDICT_RESUME).status == KAOS_OK, "a verdict");
}

void calls(kaos_handle_t service, const Child& c)
{
	for (u64 i = 0; i < kAdds; i++) {
		for (u64 k = 0; k < 4; k++) {
			msg()[k] = i * k;
		}
		const kaos_sysret r = call_short(KAOS_SYS_IPC_CALL, service, kAdd, kaos_meta(4, 0));
		check(r.status == KAOS_OK && r.r1 == 6 * i, "a sum");
	}
	budget(g_start->sched);
	budget(c.sched);
	for (u64 i = 0; i < kWorks; i++) {
		msg()[0] = kMs;
		check(call_short(KAOS_SYS_IPC_CALL, service, kWork, kaos_meta(1, 0)).status == KAOS_OK,
		      "work");
	}
	const u64 mine = kBudget - left(g_start->sched), its = kBudget - left(c.sched);
	check(its >= kWorks * kMs && mine < its / 2, "the peer's work is not on its own budget");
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
	const kaos_handle_t door = call(KAOS_SYS_ENDPOINT_CREATE, 0).r1;
	const kaos_handle_t service = call(KAOS_SYS_ENDPOINT_CREATE, 0).r1;
	Child c;
	if (l.load("system/test/demopeer", KAOS_AUTH_LOG, c) != nullptr) {
		give_up("no peer");
	}
	c.start->word[kDoor] = Loader::grant(c, door, KAOS_RIGHT_CALL);
	c.start->word[kService] = Loader::grant(c, service, KAOS_RIGHT_REPLY);
	const kaos_handle_t badge = call(KAOS_SYS_BADGE_MINT, door, kFaults).r1;
	check(call(KAOS_SYS_FAULT_BIND, c.domain, badge).status == KAOS_OK, "fault_bind");
	close(badge);
	check(Loader::start(c, KAOS_INIT_PRIORITY, true), "the peer did not start");
	Line() << "demo: a second domain runs";
	Line() << "demo: rings: " << rings(door) << " messages there and back";
	faults(door, c);
	Line() << "demo: faults: the peer's page fault was served here, and it went on";
	calls(service, c);
	Line() << "demo: calls: " << kAdds + kWorks << " answered, on the peer's own budget";
	check(call_short(KAOS_SYS_IPC_CALL, service, kLeave).status == KAOS_OK, "the last call");
	const kaos_handle_t token = fault(door, kHole + kPage);
	msg()[0] = 55;
	check(call(KAOS_SYS_IPC_REPLY, token, KAOS_VERDICT_KILL_DOMAIN, kaos_meta(1, 0)).status ==
	          KAOS_OK,
	      "the last verdict");
	check(Loader::finish(c) == 55, "the peer's end");
	Line() << "demo: faults: the peer's second one ended it";
	Line() << "demo: cores=" << support->cores_online
	       << " selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	Line() << "KAOS DONE status=" << u64{g_bad};
	const kaos_handle_t root = call(KAOS_SYS_LEASE, KAOS_LEASE_OP_ROOT).r1;
	const kaos_handle_t off =
	    call(KAOS_SYS_LEASE, KAOS_LEASE_OP_TRAP, root, 1 << KAOS_TRAP_FN_SYSTEM_OFF).r1;
	(void)call(KAOS_SYS_LEASE, KAOS_LEASE_OP_TRAP_CALL, off, KAOS_TRAP_FN_SYSTEM_OFF);
	give_up("the machine is still on");
}
