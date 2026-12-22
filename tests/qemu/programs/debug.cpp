// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A debugger (LLD-02.7 §8): it dumps a program that hangs, without a stop; answers another's
// faults with each kind of verdict; stops a sleeper, whose call is then made again; and stops and
// resumes threads that count and threads that call, from two threads at once.
#include "debug.hpp"

#include "loader.hpp"

#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>
#include <libc-min/string.h>

using namespace p1;

const char* const p1::kProgram = "debug";

namespace {

constexpr u32 kRounds = 150;
constexpr u64 kStack = 4 * kPage, kBadge = 0xDEB;

alignas(16) u8 g_stack[2][kStack];
kaos_handle_t g_service;
kaos_handle_t g_worker[kWorkers + 1];
u64 g_counts; // the address of State::count in the storm
kaos_handle_t g_storm;
u64 g_echoes, g_calls; // answered, and made

u64 ptr(const void* p)
{
	return reinterpret_cast<u64>(p);
}
volatile u64* msg()
{
	return reinterpret_cast<volatile u64*>(g_start->msg_page);
}
kaos_sysret debug(u64 op, kaos_handle_t h, u64 a = 0, u64 b = 0, u64 c = 0)
{
	return call(KAOS_SYS_DEBUG, op, h, a, b, c);
}
u64 deadline() // for what should take no time
{
	return now() + 10 * u64{g_support->timebase_hz};
}
u64 peek(kaos_handle_t domain, u64 va)
{
	u64 w = 0;
	check(debug(KAOS_DEBUG_OP_MEM_READ, domain, va, ptr(&w), 1).status == KAOS_OK, "MEM_READ");
	return w;
}
void poke(kaos_handle_t domain, u64 va, u64 w)
{
	check(debug(KAOS_DEBUG_OP_MEM_WRITE, domain, va, ptr(&w), 1).status == KAOS_OK, "MEM_WRITE");
}

Child peer(Loader& l, Part part)
{
	Child c;
	if (l.load("system/test/debugpeer", KAOS_AUTH_LOG, c) != nullptr) {
		give_up("no peer");
	}
	c.start->word[kPart] = u64(part);
	c.start->word[kService] = Loader::grant(c, g_service, KAOS_RIGHT_CALL);
	return c;
}
void go(Child& c)
{
	if (!Loader::start(c, KAOS_INIT_PRIORITY, true)) {
		give_up("a peer did not start");
	}
}
// A call with `tag`: its word, and `token` to answer it with.
u64 expect(u64 tag, kaos_handle_t& token)
{
	const kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, g_service);
	check(r.status == KAOS_OK && r.r1 == tag, "a peer's call");
	token = r.r4;
	return *msg();
}
void answer(kaos_handle_t token, u64 tag, u32 words = 0)
{
	check(call(KAOS_SYS_IPC_REPLY, token, tag, kaos_meta(words, 0)).status == KAOS_OK, "a reply");
}
u64 hello(Child& c)
{
	go(c);
	kaos_handle_t token = 0;
	const u64 state = expect(kHello, token);
	answer(token, 0);
	return state;
}
// Handles to the threads of `domain`; how many.
u32 threads(kaos_handle_t domain, kaos_handle_t* h, u32 max)
{
	u64 koid[3], cursor = 0; // fewer than there are: more than one call
	u32 n = 0;
	do {
		const kaos_sysret r = debug(KAOS_DEBUG_OP_THREADS, domain, cursor, ptr(koid), 3);
		if (r.status != KAOS_OK) {
			check(false, "THREADS");
			break;
		}
		for (u64 i = 0; i < r.r1; i++) {
			check(koid[i] > cursor, "the order of the threads");
			const kaos_sysret o = debug(KAOS_DEBUG_OP_OPEN, domain, koid[i]);
			if (o.status == KAOS_OK && n < max) {
				h[n++] = o.r1;
			}
		}
		cursor = r.r2;
	} while (cursor != 0);
	return n;
}

// Its registers, once it is somewhere they can be had. The call's results.
kaos_sysret regs(kaos_handle_t t, kaos_regs& r)
{
	const u64 end = deadline();
	kaos_sysret s = debug(KAOS_DEBUG_OP_REGS_GET, t, ptr(&r));
	while ((s.status == KAOS_BUSY || s.status == KAOS_NOT_STOPPED) && now() < end) {
		yield();
		s = debug(KAOS_DEBUG_OP_REGS_GET, t, ptr(&r));
	}
	return s;
}
// The same, once it is in a wait of that kind.
kaos_sysret in_wait(kaos_handle_t t, u64 kind, kaos_regs& r)
{
	const u64 end = deadline();
	kaos_sysret s = regs(t, r);
	while ((s.status != KAOS_OK || s.r1 != kind) && now() < end) {
		yield();
		s = regs(t, r);
	}
	return s;
}

void hung(Loader& l)
{
	const kaos_handle_t served = g_service;
	Child c = peer(l, Part::Hung);
	const u64 callee = c.start->word[kService], stack = c.stack_top;
	(void)hello(c);
	kaos_handle_t t[8]{};
	const u64 end = deadline();
	u32 n = threads(c.domain, t, 8);
	while (n != kHung + 1 && now() < end) {
		for (u32 i = 0; i < n; i++) {
			close(t[i]);
		}
		yield();
		n = threads(c.domain, t, 8);
	}
	check(n == kHung + 1, "the threads of a hung program");
	for (u32 i = 0; i < n; i++) {
		kaos_regs r{};
		const kaos_sysret s = in_wait(t[i], KAOS_WAIT_COMMITTED, r);
		check(s.status == KAOS_OK && s.r1 == KAOS_WAIT_COMMITTED, "a hung thread's registers");
		check(r.x[16] == KAOS_SYS_IPC_CALL && r.x[9] == callee && r.x[10] == kEcho,
		      "what a hung thread asked");
		check(i != 0 || (r.x[1] <= stack && r.x[1] > stack - 16 * kPage), "its stack");
		check((peek(c.domain, (r.pc - 4) & ~u64{7}) >> (r.pc - 4) % 8 * 8 & 0xFFFF) == 0x73,
		      "the ecall before its pc");
		check(debug(KAOS_DEBUG_OP_REGS_SET, t[i], ptr(&r)).status == KAOS_NOT_STOPPED,
		      "a write to a thread in a call");
		kaos_thread_info info{};
		check(call(KAOS_SYS_THREAD_INFO, t[i], ptr(&info)).status == KAOS_OK &&
		          info.state == KAOS_THREAD_BLOCKED && info.stop_count == 0 &&
		          info.wait_kind == KAOS_WAIT_COMMITTED && info.wait_serial == s.r2,
		      "a thread's wait");
		close(t[i]);
	}
	check(call(KAOS_SYS_DOMAIN_KILL, c.domain, 3).status == KAOS_OK, "domain_kill");
	check(Loader::finish(c) == 3, "the hung program's end");
	check(g_service == served, "the service");
}

// The next fault, of kind `kind`; the token.
kaos_handle_t fault(u64 kind, u64 address, u64 (&w)[KAOS_KMSG_FAULT_WORDS])
{
	const kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, g_service);
	for (u32 i = 0; i < KAOS_KMSG_FAULT_WORDS; i++) {
		w[i] = msg()[i];
	}
	check(r.status == KAOS_OK && r.r1 == KAOS_KMSG_FAULT && r.r3 == kBadge &&
	          r.r2 == (KAOS_META_KERNEL | KAOS_KMSG_FAULT_WORDS),
	      "a fault's message");
	check(w[KAOS_FAULT_W_KIND] == kind && w[KAOS_FAULT_W_ADDRESS] == address, "a fault's kind");
	return r.r4;
}
void faults(Loader& l)
{
	Child c = peer(l, Part::Faulter);
	const kaos_handle_t badge = call(KAOS_SYS_BADGE_MINT, g_service, kBadge).r1;
	check(call(KAOS_SYS_FAULT_BIND, c.domain, badge).status == KAOS_OK, "fault_bind");
	close(badge);
	go(c);
	u64 w[KAOS_KMSG_FAULT_WORDS];
	// A page for it, and its load is made again.
	kaos_handle_t token = fault(KAOS_FAULT_UNMAPPED, kHole + 8, w);
	check(w[KAOS_FAULT_W_SYNDROME0] == 13 && w[KAOS_FAULT_W_FLAGS] == KAOS_FAULT_F_USER_WINDOW,
	      "a load's fault");
	const kaos_handle_t page = call(KAOS_SYS_MEM_CREATE, 1).r1;
	check(call(KAOS_SYS_VM_MAP, c.domain, page, 0, 1, kHole, kReadWrite | u64{KAOS_MAP_FIXED})
	              .status == KAOS_OK,
	      "vm_map");
	close(page);
	poke(c.domain, kHole + 8, kFilled);
	answer(token, KAOS_VERDICT_RESUME);
	// Over a breakpoint.
	token = fault(KAOS_FAULT_BREAKPOINT, 0, w);
	check(w[KAOS_FAULT_W_SYNDROME0] == 3, "a breakpoint's cause");
	msg()[0] = w[KAOS_FAULT_W_PC] + 4;
	msg()[1] = w[KAOS_FAULT_W_SP];
	msg()[2] = kSkipped;
	answer(token, KAOS_VERDICT_RESUME_AT, 3);
	// Registers of its own choice, as a signal's return has them (HLD-10 §4.5).
	token = fault(KAOS_FAULT_ILLEGAL, 0, w);
	kaos_regs r{};
	check(debug(KAOS_DEBUG_OP_REGS_GET, c.thread, ptr(&r)).status == KAOS_OK &&
	          r.pc == w[KAOS_FAULT_W_PC] && r.x[1] == w[KAOS_FAULT_W_SP] && r.x[17] == 1,
	      "the registers of a fault");
	r.pc += 4;
	r.x[17] = kEdited;
	check(debug(KAOS_DEBUG_OP_REGS_SET, c.thread, ptr(&r)).status == KAOS_OK,
	      "the registers of a fault, written");
	answer(token, KAOS_VERDICT_RESUME);
	check(expect(kSlept, token) == 0, "a fault that was not made good");
	answer(token, 0);
	// And no more of it.
	token = fault(KAOS_FAULT_UNMAPPED, kHole + kPage, w);
	check(w[KAOS_FAULT_W_FLAGS] == (u64{KAOS_FAULT_F_USER_WINDOW} | KAOS_FAULT_F_WRITE),
	      "a store's fault");
	msg()[0] = 55;
	answer(token, KAOS_VERDICT_KILL_DOMAIN, 1);
	check(Loader::finish(c) == 55, "KILL_DOMAIN");
	const kaos_sysret gone = call_short(KAOS_SYS_IPC_RECV, g_service);
	check(gone.status == KAOS_OK && gone.r1 == KAOS_KMSG_BADGE_GONE && gone.r3 == kBadge,
	      "the end of the binding");

	Child lone = peer(l, Part::Lone);
	go(lone);
	check(u64(Loader::finish(lone)) == KAOS_EXIT_FAULT, "a fault with nobody to hear of it");
}

void sleeper(Loader& l)
{
	Child c = peer(l, Part::Sleeper);
	const u64 word = hello(c);
	kaos_regs r{}, again{};
	const kaos_sysret first = in_wait(c.thread, KAOS_WAIT_RESTARTABLE, r);
	check(first.status == KAOS_OK && r.x[16] == KAOS_SYS_ADDR_WAIT && r.x[9] == word, "a sleeper");
	check(debug(KAOS_DEBUG_OP_STOP, c.thread).r1 == 1, "STOP");
	const u64 end = deadline();
	kaos_thread_info info{};
	while (call(KAOS_SYS_THREAD_INFO, c.thread, ptr(&info)).status == KAOS_OK &&
	       info.state != KAOS_THREAD_PARKED && now() < end) {
		yield();
	}
	check(info.state == KAOS_THREAD_PARKED && info.stop_count == 1, "a stopped thread");
	const kaos_sysret stopped = regs(c.thread, again);
	check(stopped.status == KAOS_OK && (stopped.r3 & KAOS_DEBUG_FRAME_REWOUND) != 0 &&
	          memcmp(&r, &again, sizeof(r)) == 0,
	      "a stopped sleeper is not where it slept");
	check(debug(KAOS_DEBUG_OP_RESUME, c.thread).status == KAOS_OK, "RESUME");
	const kaos_sysret second = in_wait(c.thread, KAOS_WAIT_RESTARTABLE, again);
	check(second.status == KAOS_OK && second.r1 == KAOS_WAIT_RESTARTABLE && second.r2 > first.r2 &&
	          memcmp(&r, &again, sizeof(r)) == 0,
	      "the call was not made again as it was");
	// It has not seen this, but will as it calls again.
	poke(c.domain, word, 1);
	check(debug(KAOS_DEBUG_OP_STOP, c.thread).status == KAOS_OK &&
	          debug(KAOS_DEBUG_OP_RESUME, c.thread).status == KAOS_OK,
	      "STOP and RESUME");
	kaos_handle_t token = 0;
	check(expect(kSlept, token) == KAOS_WOULD_BLOCK, "what a resumed sleep returned");
	answer(token, 0);
	check(Loader::finish(c) == 0, "the sleeper's end");
}

[[noreturn]] void echo(u64 /*unused*/)
{
	for (;;) {
		const kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, g_service);
		if (r.status != KAOS_OK || r.r1 < kEcho) {
			// The storm's last word: it stands still until this is answered.
			g_calls = peek(g_storm, g_counts + 8) + peek(g_storm, g_counts + 24);
			answer(r.r4, 0);
			exit(r.r1 == kSlept ? 0 : 1);
		}
		__atomic_fetch_add(&g_echoes, 1, __ATOMIC_RELAXED);
		(void)call(KAOS_SYS_IPC_REPLY, r.r4, r.r1 + 1);
	}
}
// One of two that stop the same threads: whatever one of them stops stays stopped until it says so.
u64 stopper(u32 seed)
{
	u64 moved = 0;
	for (u32 i = 0; i < kRounds; i++) {
		const u32 which = (i * 7 + seed * 3) % kWorkers;
		const kaos_handle_t t = g_worker[which];
		const u64 count = g_counts + 8 * u64{which};
		kaos_regs r{};
		if (debug(KAOS_DEBUG_OP_STOP, t).status != KAOS_OK || regs(t, r).status != KAOS_OK) {
			return ~u64{0};
		}
		u64 before = 0, after = 0;
		(void)debug(KAOS_DEBUG_OP_MEM_READ, g_storm, count, ptr(&before), 1);
		for (u32 k = 0; k < 4; k++) {
			yield();
		}
		(void)debug(KAOS_DEBUG_OP_MEM_READ, g_storm, count, ptr(&after), 1);
		moved += before != after;
		if (debug(KAOS_DEBUG_OP_RESUME, t).status != KAOS_OK) {
			return ~u64{0};
		}
		yield();
	}
	return moved;
}
[[noreturn]] void second_stopper(u64 /*unused*/)
{
	exit(stopper(1));
}
kaos_handle_t spawn(void (*body)(u64), u32 i)
{
	kaos_thread_args args{};
	args.sched = g_start->sched;
	args.pc = reinterpret_cast<u64>(body);
	args.sp = reinterpret_cast<u64>(g_stack[i] + kStack);
	args.msg_memory = call(KAOS_SYS_MEM_CREATE, 1, KAOS_MEM_EAGER).r1; // the last word has words
	const kaos_sysret t = call(KAOS_SYS_THREAD_CREATE, g_start->domain, ptr(&args));
	if (t.status != KAOS_OK || call(KAOS_SYS_THREAD_START, t.r1).status != KAOS_OK) {
		give_up("no thread");
	}
	close(args.msg_memory);
	return t.r1;
}
u64 storm(Loader& l)
{
	Child c = peer(l, Part::Storm);
	go(c);
	// Its workers may call before it has said where its State is.
	u64 state = 0;
	while (state == 0) {
		const kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, g_service);
		if (r.status != KAOS_OK) {
			give_up("no storm");
		}
		if (r.r1 == kHello) {
			state = *msg();
		} else {
			g_echoes++;
		}
		answer(r.r4, r.r1 + 1);
	}
	g_storm = c.domain;
	g_counts = state + __builtin_offsetof(State, count);
	kaos_handle_t t[kWorkers + 1]{};
	check(threads(c.domain, t, kWorkers + 1) == kWorkers + 1, "the storm's threads");
	for (u32 i = 0; i < kWorkers; i++) {
		g_worker[i] = t[i + 1]; // the first thread is the oldest
	}
	const kaos_handle_t server = spawn(echo, 0), other = spawn(second_stopper, 1);
	check(stopper(0) == 0, "a stopped thread ran");
	check(wait(other) == 0, "a stopped thread ran, by the second");
	close(other);
	for (u32 i = 0; i < kWorkers; i++) {
		kaos_thread_info info{};
		check(call(KAOS_SYS_THREAD_INFO, g_worker[i], ptr(&info)).status == KAOS_OK &&
		          info.stop_count == 0 && info.state != KAOS_THREAD_PARKED,
		      "a thread is still stopped");
		check(debug(KAOS_DEBUG_OP_RESUME, g_worker[i]).status == KAOS_INVALID, "one resume more");
	}
	u64 counted = 0;
	for (u32 i = 0; i < kWorkers; i++) {
		counted += peek(c.domain, g_counts + 8 * u64{i}) != 0;
	}
	check(counted == kWorkers, "a thread that never ran");
	poke(c.domain, state + __builtin_offsetof(State, over), 1);
	check(wait(server) == 0, "the storm's last word");
	close(server);
	check(g_calls == g_echoes, "a call that was made twice, or not");
	for (const kaos_handle_t h : t) {
		close(h);
	}
	check(Loader::finish(c) == 0, "the storm's end");
	return g_calls;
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
	g_service = call(KAOS_SYS_ENDPOINT_CREATE, 0).r1;
	hung(l);
	faults(l);
	sleeper(l);
	const u64 calls = storm(l);
	Line() << "debug: stops=" << u64{2} * kRounds << " calls=" << (calls != 0 ? "some" : "none")
	       << " selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	exit(g_bad);
}
