// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The call path between domains (LLD-02.2 §8.3): two threads serve one endpoint that a program
// on each core calls; callers of whom one is killed while its call is with the server; the calls'
// refusals; and every frame comes back.
#include "ipcpeer.hpp"
#include "loader.hpp"

#include <kaos/abi/kinds.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>

using namespace p1;

const char* const p1::kProgram = "ipc";

namespace {

#ifdef KAOS_IPC_ONE_SHORT // the control
constexpr bool kOneShort = true;
#else
constexpr bool kOneShort = false;
#endif
constexpr u32 kMaxPeers = 4;
constexpr u64 kRoundsEach = 400;
constexpr u64 kSession = 0x5E55'0000; // and the caller's number: its badge's value
constexpr u64 kStack = 4 * kPage;

alignas(16) u8 g_stack[kStack];
kaos_handle_t g_endpoint;
u32 g_peers, g_left;
u32 g_calls, g_caps, g_dropped, g_wrong;

void bump(u32& n, u32 by = 1)
{
	__atomic_fetch_add(&n, by, __ATOMIC_RELAXED);
}
void wrong(const char* what)
{
	bump(g_wrong);
	Line() << "ipc: wrong: " << what;
}

// Checks an echo's words and capabilities, and inverts the words.
void turn(volatile u64* m, u64 tag, u32 n, u32 caps, u64 badge)
{
	const u64 who = m[0] >> 32, round = tag >> 8;
	bool same = shape(round).words == n && shape(round).caps == caps;
	for (u32 i = 0; i < n - caps; i++) {
		same = same && m[i] == word(who, round, i);
		m[i] = ~m[i];
	}
	if (n != 0 && caps < n && who + kSession != badge) {
		wrong("another caller's session");
	}
	if (n != 0 && !same) {
		wrong("a message's words");
	}
	for (u32 i = 0; i < caps; i++) {
		const kaos_sysret c = call(KAOS_SYS_CAP_INFO, m[n - caps + i]);
		if (c.status != KAOS_OK || c.r1 != KAOS_KIND_MEMORY) {
			wrong("a capability");
		}
	}
	if (caps == 3 && round % 16 == 2) { // what it names is the sender's memory
		const u64 va = map(m[n - 1], 0, 1, KAOS_PROT_READ);
		if (va == 0 || *words(va) != word(who, 2, 1)) {
			wrong("a memory that was sent");
		}
		if (va != 0) {
			unmap(va, 1);
		}
	}
}

// Answers calls until the endpoint is gone, which is after the last caller's goodbye.
void serve(u64 page)
{
	volatile u64* const m = words(page);
	kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, g_endpoint);
	while (r.status == KAOS_OK) {
		bump(g_calls);
		const u64 token = r.r4, tag = r.r1;
		const u32 n = kaos_meta_words(r.r2), caps = kaos_meta_recv_caps(r.r2);
		if (u8(tag) == kDrop) {
			bump(g_dropped);
			close(token);
			r = call_short(KAOS_SYS_IPC_RECV, g_endpoint);
		} else if (u8(tag) == kBye) {
			if (call(KAOS_SYS_IPC_REPLY, token, tag, 0).status != KAOS_OK) {
				wrong("a reply to a goodbye");
			}
			if (__atomic_sub_fetch(&g_left, 1, __ATOMIC_ACQ_REL) == 0) {
				close(g_endpoint);
			}
			r = call_short(KAOS_SYS_IPC_RECV, g_endpoint);
		} else if (caps == 0) {
			turn(m, tag, n, 0, r.r3);
			const u32 back = kOneShort && n == 32 ? 31 : n;
			r = call_short(KAOS_SYS_IPC_REPLY_RECV, token, tag, kaos_meta(back, 0), g_endpoint);
		} else {
			kaos_handle_t sent[3];
			for (u32 i = 0; i < caps; i++) {
				sent[i] = m[n - caps + i];
			}
			turn(m, tag, n, caps, r.r3);
			bump(g_caps, caps);
			if (call(KAOS_SYS_IPC_REPLY, token, tag, kaos_meta(n, caps)).status != KAOS_OK) {
				wrong("a reply");
			}
			for (u32 i = 0; i < caps; i++) {
				close(sent[i]);
			}
			r = call_short(KAOS_SYS_IPC_RECV, g_endpoint);
		}
	}
	if (r.status != KAOS_REVOKED) {
		wrong("the end of the endpoint");
	}
}
[[noreturn]] void second(u64 page)
{
	serve(page);
	exit(0);
}

kaos_handle_t endpoint(u64 limit)
{
	const kaos_sysret e = call(KAOS_SYS_ENDPOINT_CREATE, limit);
	check(e.status == KAOS_OK, "endpoint_create");
	return e.r1;
}
Child peer(Loader& l, kaos_handle_t e, u64 number, u64 rounds)
{
	Child c;
	if (l.load("system/test/ipcpeer", KAOS_AUTH_LOG, c) != nullptr) {
		give_up("no caller");
	}
	// Its own session, whose only handle it has.
	const kaos_sysret s = call(KAOS_SYS_BADGE_MINT, e, kSession + number);
	check(s.status == KAOS_OK, "badge_mint");
	c.start->word[kEndpoint] = Loader::grant(c, s.r1, KAOS_RIGHT_CALL);
	close(s.r1);
	c.start->word[kNumber] = number;
	c.start->word[kRounds] = rounds;
	check(Loader::start(c, KAOS_INIT_PRIORITY, rounds != 0), "a caller did not start");
	return c;
}

// A session's end is told once, before the calls and when its last CALL has gone.
void sessions()
{
	const kaos_handle_t e = endpoint(0);
	check(call(KAOS_SYS_BADGE_MINT, e, 0).status == KAOS_INVALID, "a session without a value");
	const kaos_sysret a = call(KAOS_SYS_BADGE_MINT, e, 77);
	const kaos_sysret b = call(KAOS_SYS_CAP_COPY, a.r1, KAOS_RIGHT_CALL, 0);
	check(a.status == KAOS_OK && b.status == KAOS_OK, "badge_mint");
	close(a.r1);
	check(call_short(KAOS_SYS_IPC_RECV, e, 1).status == KAOS_WOULD_BLOCK, "a session that lives");
	close(b.r1);
	const kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, e, 1);
	check(r.status == KAOS_OK && r.r1 == KAOS_KMSG_BADGE_GONE && r.r2 == KAOS_META_KERNEL &&
	          r.r3 == 77 && r.r4 == 0,
	      "a session's end");
	check(call_short(KAOS_SYS_IPC_RECV, e, 1).status == KAOS_WOULD_BLOCK, "told twice");
	// A badge says whose it is, and one that is revoked is told of no more.
	const kaos_sysret c = call(KAOS_SYS_BADGE_MINT, e, 78);
	kaos_cap_info i{};
	check(call(KAOS_SYS_CAP_INFO, c.r1, reinterpret_cast<u64>(&i)).status == KAOS_OK &&
	          i.aux0 == call(KAOS_SYS_CAP_INFO, e).r3 && i.aux1 == 78,
	      "a badge's own facts");
	const kaos_sysret v = call(KAOS_SYS_BADGE_REVOKE, e, 78);
	check(v.status == KAOS_OK && v.r1 == 0, "badge_revoke");
	check(call_short(KAOS_SYS_IPC_CALL, c.r1, 0, 0, 1).status == KAOS_REVOKED, "a revoked badge");
	close(c.r1);
	check(call_short(KAOS_SYS_IPC_RECV, e, 1).status == KAOS_WOULD_BLOCK, "a revoked one's end");
	close(e);
}

// Refusals a program can bring about alone; two threads' are the host tests'.
void refusals()
{
	const kaos_handle_t e = endpoint(1);
	const auto is = [](const kaos_sysret& r, u64 want, const char* what) {
		check(r.status == want && (r.r1 | r.r2 | r.r3 | r.r4) == 0, what);
	};
	is(call(KAOS_SYS_ENDPOINT_CREATE, 4097), KAOS_INVALID, "a queue too long");
	is(call_short(KAOS_SYS_IPC_CALL, 0), KAOS_BAD_HANDLE, "a call to nothing");
	is(call_short(KAOS_SYS_IPC_CALL, g_start->sched), KAOS_BAD_HANDLE, "a call to no endpoint");
	is(call_short(KAOS_SYS_IPC_CALL, e, 0, 33), KAOS_INVALID, "33 words");
	is(call_short(KAOS_SYS_IPC_CALL, e, 0, KAOS_META_KERNEL), KAOS_INVALID, "a kernel's message");
	is(call_short(KAOS_SYS_IPC_CALL, e, 0, KAOS_META_BOUNDED, 1), KAOS_INVALID, "a bounded poll");
	is(call_short(KAOS_SYS_IPC_CALL, e, 0, 32, 1), KAOS_WOULD_BLOCK, "a call that polls");
	is(call_short(KAOS_SYS_IPC_RECV, e, 1), KAOS_WOULD_BLOCK, "a receive that polls");
	is(call(KAOS_SYS_IPC_REPLY, e), KAOS_BAD_HANDLE, "a reply to no token");
	is(call_short(KAOS_SYS_IPC_REPLY_RECV, 0, 0, 0, e, 1), KAOS_BAD_HANDLE, "a reply to nothing");
	words(g_start->msg_page)[0] = 0;
	is(call_short(KAOS_SYS_IPC_CALL, e, 0, kaos_meta(1, 1), 1), KAOS_BAD_HANDLE, "no capability");
	const u64 ns = 2'000'000, t0 = now();
	const u64 soon = t0 * 1'000'000'000 / g_support->timebase_hz + ns; // past boot's own zero
	is(call_short(KAOS_SYS_IPC_RECV, e, soon), KAOS_TIMED_OUT, "a receive with a deadline");
	is(call_short(KAOS_SYS_IPC_CALL, e, 0, 0, soon), KAOS_TIMED_OUT, "a call with a deadline");
	const kaos_sysret weak = call(KAOS_SYS_CAP_COPY, e, KAOS_RIGHT_INSPECT, 0);
	is(call_short(KAOS_SYS_IPC_CALL, weak.r1), KAOS_NO_RIGHTS, "a call without the right");
	is(call_short(KAOS_SYS_IPC_RECV, weak.r1), KAOS_NO_RIGHTS, "a receive without the right");
	close(e);
	is(call_short(KAOS_SYS_IPC_CALL, weak.r1), KAOS_NO_RIGHTS, "a call to an end");
	close(weak.r1);
}

// A caller killed with its call taken, and one whose endpoint goes while it is queued.
void ends(Loader& l)
{
	const kaos_handle_t e = endpoint(0);
	Child a = peer(l, e, 0, 0);
	const kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, e);
	check(r.status == KAOS_OK, "the call of one to be killed");
	check(call(KAOS_SYS_THREAD_CTL, KAOS_THREAD_OP_KILL, a.thread, u64(-7)).status == KAOS_OK,
	      "the kill");
	check(Loader::finish(a) == -7, "the killed caller's code");
	check(call(KAOS_SYS_IPC_REPLY, r.r4).status == KAOS_REVOKED, "a reply to the dead");
	const kaos_sysret gone = call_short(KAOS_SYS_IPC_RECV, e); // its domain's handles are closed
	check(gone.status == KAOS_OK && gone.r1 == KAOS_KMSG_BADGE_GONE && gone.r3 == kSession,
	      "a dead caller's session");
	Child b = peer(l, e, 0, 0);
	for (u32 i = 0; i < 100; i++) {
		yield();
	}
	close(e);
	check(Loader::finish(b) == KAOS_REVOKED, "a queued caller whose endpoint went");
}

bool settles(u64 frames)
{
	const u64 end = now() + 10 * u64{g_support->timebase_hz};
	while (frames_used() > frames) {
		if (now() > end) {
			return false;
		}
		yield();
	}
	return true;
}

kaos_handle_t second_server()
{
	const kaos_sysret m = call(KAOS_SYS_MEM_CREATE, 1, KAOS_MEM_EAGER);
	const u64 page = map(m.r1, 0, 1, kReadWrite);
	kaos_thread_args args{};
	args.sched = g_start->sched;
	args.pc = reinterpret_cast<u64>(&second);
	args.sp = reinterpret_cast<u64>(g_stack + kStack);
	args.arg0 = page;
	args.msg_memory = m.r1;
	const kaos_sysret t =
	    call(KAOS_SYS_THREAD_CREATE, g_start->domain, reinterpret_cast<u64>(&args));
	if (page == 0 || t.status != KAOS_OK || call(KAOS_SYS_THREAD_START, t.r1).status != KAOS_OK) {
		give_up("no second server");
	}
	close(m.r1);
	return t.r1;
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
	refusals();
	sessions();
	ends(l);
	const u64 frames = frames_used();
	g_endpoint = endpoint(0);
	g_left = g_peers = support->cores_online < kMaxPeers ? support->cores_online : kMaxPeers;
	Child c[kMaxPeers];
	for (u32 i = 0; i < g_peers; i++) {
		c[i] = peer(l, g_endpoint, i + 1, kRoundsEach);
	}
	const kaos_handle_t other = second_server();
	serve(start->msg_page);
	(void)wait(other);
	close(other);
	for (u32 i = 0; i < g_peers; i++) {
		check(Loader::finish(c[i]) == 0, "a caller found something wrong");
	}
	check(g_wrong == 0, "the servers");
	// The second server's page and stack stay, with the tables of new addresses.
	check(settles(frames + 16), "a caller's frames did not come back");
	Line() << "ipc: callers=" << g_peers << " echoes=" << g_peers * kRoundsEach
	       << " calls=" << (g_calls >= g_peers * kRoundsEach ? "enough" : "too few")
	       << " caps=" << g_caps << " dropped=" << g_dropped
	       << " selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	exit(g_bad);
}
