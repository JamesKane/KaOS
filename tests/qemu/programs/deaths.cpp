// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Domains killed under those who talk to them: a server with one call taken and one on its queue
// (LLD-02.2 §8.3 "Deaths"); and the other side of a pair of rings, while this side sleeps on a full
// one (LLD-02.9 §8.3 `ring.peer-kill`), whose sealed memory can still be read (LLD-02.4 §8.3).
#include "deaths.hpp"

#include "loader.hpp"

using namespace p1;

const char* const p1::kProgram = "deaths";

namespace {

constexpr u32 kRounds = 5;
constexpr u64 kStack = 4 * kPage;

alignas(16) u8 g_stack[kStack];
kaos_handle_t g_victim;
u32 g_asleep;
u64 g_killed_at;

kaos_domain_info info(kaos_handle_t domain)
{
	kaos_domain_info i{};
	check(call(KAOS_SYS_DOMAIN_INFO, domain, reinterpret_cast<u64>(&i)).status == KAOS_OK,
	      "domain_info");
	return i;
}
// Until it is reaped.
void reaped(kaos_handle_t domain, std::int64_t code)
{
	const u64 end = now() + 10 * u64{g_support->timebase_hz};
	kaos_domain_info i = info(domain);
	while (i.state != KAOS_DOMAIN_DEAD && now() < end) {
		yield();
		i = info(domain);
	}
	check(i.state == KAOS_DOMAIN_DEAD && i.exit_code == code && i.live_threads == 0,
	      "a domain that was not reaped");
}
// It is dead, its thread is let go of too, and nobody has anything of it: no frame is left to it.
void buried(Child& c, std::int64_t code)
{
	check(wait(c.thread) == code, "a dead thread's code");
	close(c.thread);
	close(c.sched);
	const u64 end = now() + g_support->timebase_hz;
	while (info(c.domain).frames_used != 0 && now() < end) {
		yield();
	}
	check(info(c.domain).frames_used == 0, "a dead domain has frames");
	close(c.domain);
}
Child peer(Loader& l, Part part)
{
	Child c;
	if (l.load("system/test/deathspeer", KAOS_AUTH_LOG, c) != nullptr) {
		give_up("no peer");
	}
	c.start->word[kPart] = u64(part);
	return c;
}
void go(Child& c)
{
	check(Loader::start(c, KAOS_INIT_PRIORITY, true), "a peer did not start");
}

void server(Loader& l)
{
	const kaos_handle_t e = call(KAOS_SYS_ENDPOINT_CREATE, 0).r1;
	const kaos_handle_t ready = call(KAOS_SYS_ENDPOINT_CREATE, 0).r1;
	Child s = peer(l, Part::Server), taken = peer(l, Part::Client), queued = peer(l, Part::Client);
	s.start->word[kService] = Loader::grant(s, e, KAOS_RIGHT_REPLY);
	s.start->word[kReady] = Loader::grant(s, ready, KAOS_RIGHT_CALL);
	taken.start->word[kService] = Loader::grant(taken, e, KAOS_RIGHT_CALL);
	queued.start->word[kService] = Loader::grant(queued, e, KAOS_RIGHT_CALL);
	close(e); // the server's is the only one that receives
	go(s);
	go(taken);
	const kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, ready);
	check(r.status == KAOS_OK && r.r1 == KAOS_OK, "the server's call");
	go(queued);
	for (u32 i = 0; i < 100; i++) {
		yield();
	}
	check(call(KAOS_SYS_DOMAIN_KILL, s.domain, u64(-3)).status == KAOS_OK, "domain_kill");
	reaped(s.domain, -3);
	check(call(KAOS_SYS_IPC_REPLY, r.r4).status == KAOS_REVOKED, "a reply to the dead");
	check(Loader::finish(taken) == KAOS_CANCELED, "a call the dead server had taken");
	check(Loader::finish(queued) == KAOS_REVOKED, "a call on the dead server's queue");
	buried(s, -3);
	close(ready);
}

// Kills the other side a while after this one went to sleep.
[[noreturn]] void killer()
{
	while (__atomic_load_n(&g_asleep, __ATOMIC_ACQUIRE) == 0) {
		yield();
	}
	const u64 at = now() + g_support->timebase_hz / 200; // 5 ms
	while (now() < at) {
		yield();
	}
	__atomic_store_n(&g_killed_at, now(), __ATOMIC_RELEASE);
	exit(call(KAOS_SYS_DOMAIN_KILL, g_victim, 4).status);
}
kaos_handle_t start_killer()
{
	kaos_thread_args args{};
	args.sched = g_start->sched;
	args.pc = reinterpret_cast<u64>(&killer);
	args.sp = reinterpret_cast<u64>(g_stack + kStack);
	const kaos_sysret t =
	    call(KAOS_SYS_THREAD_CREATE, g_start->domain, reinterpret_cast<u64>(&args));
	if (t.status != KAOS_OK || call(KAOS_SYS_THREAD_START, t.r1).status != KAOS_OK) {
		give_up("no killer");
	}
	return t.r1;
}

// Timebase ticks from the kill to this side's knowing of it.
u64 ring(Loader& l)
{
	const kaos_handle_t door = call(KAOS_SYS_ENDPOINT_CREATE, 0).r1;
	Child c = peer(l, Part::Filler);
	c.start->word[kDoor] = Loader::grant(c, door, KAOS_RIGHT_CALL);
	Side s;
	kaos_handle_t give[2];
	s.make(give);
	go(c);
	const kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, door);
	auto* const m = reinterpret_cast<volatile u64*>(g_start->msg_page);
	if (r.status != KAOS_OK || kaos_meta_recv_caps(r.r2) != 2) {
		give_up("no other half");
	}
	s.take(m[0], m[1]);
	m[0] = give[0];
	m[1] = give[1];
	check(call(KAOS_SYS_IPC_REPLY, r.r4, 0, kaos_meta(2, 2)).status == KAOS_OK, "the trade");
	close(give[0]);
	close(give[1]);
	close(door);
	Out out = s.out();
	In in = s.in();
	while (in.ready() != kSlots) {
		yield();
	}
	const Message q{};
	for (u64 i = 0; i < kSlots; i++) {
		out.put(i, &q);
	}
	if (out.publish(kSlots)) {
		s.ring();
	}
	g_victim = c.domain;
	g_asleep = 0;
	const kaos_handle_t by = start_killer();
	while (!s.peer_gone) {
		if (out.prepare_wait(1) == kaos::ring::Wait::sleep) {
			__atomic_store_n(&g_asleep, 1, __ATOMIC_RELEASE);
			s.sleep();
		}
		out.end_wait();
	}
	const u64 took = now() - __atomic_load_n(&g_killed_at, __ATOMIC_ACQUIRE);
	check(wait(by) == KAOS_OK, "the kill");
	close(by);
	reaped(c.domain, 4);
	// Its owner is dead, and every page is here.
	u64 good = 0;
	for (u64 i = 0; i < kSlots; i++) {
		Message a{};
		in.get(i, &a);
		good += a.seq == i && a.value == question(i);
	}
	check(good == kSlots && !in.broken(), "a dead owner's sealed memory");
	s.end();
	close(s.ringer);
	buried(c, 4);
	return took;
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
	server(l);
	u64 best = ~u64{0};
	for (u32 i = 0; i < kRounds; i++) {
		const u64 took = ring(l);
		best = took < best ? took : best;
	}
	// The best of them: the machine under this one may take its time over any.
	const u64 us = best * 1'000'000 / support->timebase_hz;
	check(us <= 10'000, "the other side's end was told too late");
	Line() << "deaths: rounds=" << kRounds << " told_us=" << us
	       << " selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	exit(g_bad);
}
