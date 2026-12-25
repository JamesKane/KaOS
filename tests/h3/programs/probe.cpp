// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The H3 tests' program (LLD-12.2 §8): its first start word says what to be.
#include "probe.hpp"

#include "loader.hpp"

#include <cstdlib>
#include <cstring>
#include <kaos/abi/ipc.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/start.h>
#include <kaos/abi/structs.h>
#include <malloc.h>

using namespace p1;
using namespace probe;

const char* const p1::kProgram = "probe";

namespace {

constexpr u64 kBase = kaos::syshost::kWindowBase;
constexpr u64 kHere = kBase + 0x6000'0000, kHole = kBase + 0x6800'0000;
constexpr u32 kThreads = 16;
constexpr u32 kFull = u32{KAOS_PROT_READ} | KAOS_PROT_WRITE;

u64 g_arg;
const u64* g_handle; // the start handles and words, from the first

u64 at(const volatile void* p)
{
	return reinterpret_cast<u64>(p);
}
u64 made(const kaos_sysret& r, const char* what)
{
	if (r.status != KAOS_OK) {
		give_up(what);
	}
	return r.r1;
}
u64 now_ns()
{
	return now() * kaos::syshost::kTickNs;
}
kaos_handle_t signal_()
{
	return made(call(KAOS_SYS_SIGNAL_CREATE), "a signal");
}
void sleep_until(u64 when)
{
	thread_local const kaos_handle_t s_never = signal_();
	check(call(KAOS_SYS_SIGNAL_WAIT, s_never, 1, when).status == KAOS_TIMED_OUT, "a timeout");
}
[[noreturn]] void sleep_for_ever()
{
	(void)call(KAOS_SYS_SIGNAL_WAIT, signal_(), 1);
	give_up("the end of ever");
}
[[noreturn]] void done()
{
	Line() << "probe: selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	(void)call(KAOS_SYS_DOMAIN_KILL, g_start->domain, g_bad); // threads that serve have no end
	exit(u64{g_bad});
}

// A thread with a context and a message page of its own. The host thread has its own stack; the
// kernel wants one to be named.
alignas(16) char g_no_stack[16];
// Where its start and its exit word are. Not the heap: the kernel alone may know of them, and a
// leak check would be right to say so.
struct Record {
	u32 used, over;
	void (*body)(u64);
	u64 arg;
};
Record g_records[64];
void begin(u64 p)
{
	const auto& r = *reinterpret_cast<const Record*>(p);
	r.body(r.arg);
	exit(u64{0});
}
struct Thread {
	kaos_handle_t h = 0;
	Record* r = nullptr;
};
Thread thread(void (*body)(u64), u64 arg, u32 priority = KAOS_INIT_PRIORITY, bool go = true)
{
	kaos_thread_args a{};
	a.sched = made(call(KAOS_SYS_SCHED_CREATE, KAOS_SCHED_FIXED, priority), "a context");
	a.pc = reinterpret_cast<u64>(begin);
	a.sp = at(g_no_stack + sizeof(g_no_stack));
	Record* r = g_records;
	while (__atomic_exchange_n(&r->used, 1, __ATOMIC_ACQUIRE) != 0) {
		if (++r == g_records + 64) {
			give_up("too many threads");
		}
	}
	r->over = 0;
	r->body = body;
	r->arg = arg;
	a.arg0 = at(r);
	a.exit_word = at(&r->over);
	a.msg_memory = made(call(KAOS_SYS_MEM_CREATE, 1, KAOS_MEM_EAGER), "a message page");
	const kaos_handle_t h = made(call(KAOS_SYS_THREAD_CREATE, g_start->domain, at(&a)), "a thread");
	close(a.sched);
	close(a.msg_memory);
	if (go) {
		check(call(KAOS_SYS_THREAD_START, h).status == KAOS_OK, "thread_start");
	}
	return {h, r};
}
void join(const Thread& t)
{
	while (__atomic_load_n(&t.r->over, __ATOMIC_ACQUIRE) == 0) {
		(void)call(KAOS_SYS_ADDR_WAIT, at(&t.r->over), 0);
	}
	close(t.h);
	__atomic_store_n(&t.r->used, 0, __ATOMIC_RELEASE);
}

// ---- fill-flush: each value read is of a mapping that was live
// -----------------------------------

kaos_handle_t g_faults;
u32 g_ended; // the last value whose vm_unmap has returned
u32 g_seen;  // the last value read
u32 g_over;
void again(u64) // every fault of the domain: try again
{
	for (;;) {
		const kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, g_faults);
		if (r.status != KAOS_OK) {
			return;
		}
		yield();
		(void)call(KAOS_SYS_IPC_REPLY, r.r4, KAOS_VERDICT_RESUME, 0);
	}
}
void own_faults(void (*handler)(u64))
{
	g_faults = made(call(KAOS_SYS_ENDPOINT_CREATE, 0), "an endpoint");
	const kaos_handle_t badge = made(call(KAOS_SYS_BADGE_MINT, g_faults, 1), "a badge");
	check(call(KAOS_SYS_FAULT_BIND, g_start->domain, badge).status == KAOS_OK, "fault_bind");
	(void)thread(handler, 0, KAOS_INIT_PRIORITY + 1);
}
void reader(u64)
{
	const auto* const word = reinterpret_cast<const u32*>(kHere);
	while (__atomic_load_n(&g_over, __ATOMIC_ACQUIRE) == 0) {
		const u32 ended = __atomic_load_n(&g_ended, __ATOMIC_ACQUIRE);
		const u32 v = __atomic_load_n(word, __ATOMIC_ACQUIRE);
		if (v <= ended) {
			check(false, "a read of a mapping that had ended");
			return;
		}
		__atomic_store_n(&g_seen, v, __ATOMIC_RELAXED);
	}
}
void fill_flush()
{
	constexpr u32 kRounds = 1500;
	own_faults(again);
	Thread t[2];
	kaos_handle_t m[2]; // of one page each; they take turns
	u32* w[2];
	for (u32 i = 0; i < 2; i++) {
		m[i] = made(call(KAOS_SYS_MEM_CREATE, 1), "a memory");
		w[i] = reinterpret_cast<u32*>(map(m[i], 0, 1, kFull));
		*w[i] = i + 1;
	}
	check(call(KAOS_SYS_VM_MAP, g_start->domain, m[0], 0, 1, kHere,
	           u64{KAOS_PROT_READ} | KAOS_MAP_FIXED)
	              .status == KAOS_OK,
	      "vm_map");
	for (Thread& x : t) {
		x = thread(reader, 0);
	}
	for (u32 n = 1; n <= kRounds && g_bad == 0; n++) {
		// Value n is there. Its successor, once nobody can see n any more.
		__atomic_store_n(w[n % 2], n + 1, __ATOMIC_RELEASE);
		for (u32 seen = 0; seen != n && __atomic_load_n(&g_bad, __ATOMIC_RELAXED) == 0;) {
			seen = __atomic_load_n(&g_seen, __ATOMIC_RELAXED);
			// The next value is in the memory that was here before.
			check(seen <= n, "a read of a mapping that had ended");
		}
		for (const u64 until = now_ns() + n * 997 % 40'000; now_ns() < until;) {
		}
		unmap(kHere, 1);
		__atomic_store_n(&g_ended, n, __ATOMIC_RELEASE);
		check(call(KAOS_SYS_VM_MAP, g_start->domain, m[n % 2], 0, 1, kHere,
		           u64{KAOS_PROT_READ} | KAOS_MAP_FIXED)
		              .status == KAOS_OK,
		      "vm_map");
	}
	__atomic_store_n(&g_over, 1, __ATOMIC_RELEASE);
	for (const Thread& x : t) {
		join(x);
	}
	done();
}

// ---- dirty, max-map ----------------------------------------------------------------------------

[[noreturn]] void dirty()
{
	const kaos_handle_t m = made(call(KAOS_SYS_MEM_CREATE, kDirtyPages), "a memory");
	check(call(KAOS_SYS_VM_MAP, g_start->domain, m, 0, kDirtyPages, kDirtyVa,
	           u64{kReadWrite} | KAOS_MAP_FIXED)
	              .status == KAOS_OK,
	      "vm_map");
	const auto turn = [&] { // reads all, writes every third
		u64 sum = 0;
		for (u64 i = 0; i < kDirtyPages; i++) {
			sum += *reinterpret_cast<volatile u64*>(kDirtyVa + i * kPage);
		}
		check(sum == 0, "memory that nobody wrote");
		for (u64 i = 0; i < kDirtyPages; i += 3) {
			*reinterpret_cast<volatile u64*>(kDirtyVa + i * kPage + 8) = i;
		}
	};
	turn();
	Line() << "probe: selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	for (;;) { // the test clears D, and looks at its page tables
		sleep_until(now_ns() + 1'000'000);
		turn();
	}
}
void max_map() // g_arg pages of twice as many
{
	const kaos_handle_t m = made(call(KAOS_SYS_MEM_CREATE, 2 * g_arg), "a memory");
	const u64 va = map(m, 0, 2 * g_arg, kFull);
	if (va == 0) {
		give_up("a mapping");
	}
	const auto page = [&](u64 i) { // scattered: no two are neighbours
		return reinterpret_cast<volatile u64*>(va + i * 7919 % g_arg * 2 * kPage);
	};
	for (u64 i = 0; i < g_arg; i++) {
		*page(i) = i * 7919 % g_arg + 1;
	}
	u64 wrong = 0;
	for (u64 i = 0; i < g_arg; i += 7) {
		wrong += *page(i) != i * 7919 % g_arg + 1 ? 1 : 0;
	}
	check(wrong == 0, "a page's value");
	done();
}

// ---- private: memory the kernel did not map ----------------------------------------------------

struct Turn {
	u32 word, count;
};
void other(u64 p)
{
	auto& t = *reinterpret_cast<Turn*>(p);
	for (u32 n = 0; n < 200; n++) {
		while (__atomic_load_n(&t.word, __ATOMIC_ACQUIRE) != 1) {
			const u64 s = call(KAOS_SYS_ADDR_WAIT, at(&t.word), 0).status;
			if (s != KAOS_OK && s != KAOS_WOULD_BLOCK) {
				give_up("addr_wait on the heap");
			}
		}
		t.count++;
		__atomic_store_n(&t.word, 0, __ATOMIC_RELEASE);
		check(call(KAOS_SYS_ADDR_WAKE, at(&t.word), 1).status == KAOS_OK, "addr_wake");
	}
}
void private_()
{
	auto* const t = new Turn{};
	const Thread h = thread(other, at(t));
	for (u32 n = 0; n < 200; n++) {
		__atomic_store_n(&t->word, 1, __ATOMIC_RELEASE);
		check(call(KAOS_SYS_ADDR_WAKE, at(&t->word), 1).status == KAOS_OK, "addr_wake");
		while (__atomic_load_n(&t->word, __ATOMIC_ACQUIRE) != 0) {
			const u64 s = call(KAOS_SYS_ADDR_WAIT, at(&t->word), 1).status;
			if (s != KAOS_OK && s != KAOS_WOULD_BLOCK) {
				give_up("addr_wait on the heap");
			}
		}
	}
	join(h);
	check(t->count == 200, "the turns");
	delete t;
	auto* const info = new kaos_domain_info{};
	check(call(KAOS_SYS_DOMAIN_INFO, g_start->domain, at(info)).status == KAOS_OK &&
	          info->live_threads == 1,
	      "domain_info to the heap");
	delete info;
	char text[] = "probe: a line from the stack\n";
	check(call(KAOS_SYS_LOG_WRITE, at(text), sizeof(text) - 1).status == KAOS_OK, "log_write");
	check(call(KAOS_SYS_LOG_WRITE, 16, 8).status == KAOS_BAD_ADDRESS, "log_write from nowhere");
	done();
}

// ---- preempt -----------------------------------------------------------------------------------

u32 g_round[kThreads];
void spinner(u64 me)
{
	for (u32 r = 1; r <= 10; r++) {
		void* p[8];
		for (u32 i = 0; i < 8; i++) {
			p[i] = std::malloc(100 << i);
			std::memset(p[i], int(me), 100 << i);
		}
		for (void* q : p) {
			std::free(q);
		}
		__atomic_store_n(&g_round[me], r, __ATOMIC_RELEASE);
		for (u32 n = 0; n < g_arg;) { // no call: only a tick lets the others run
			n += __atomic_load_n(&g_round[n], __ATOMIC_ACQUIRE) >= r ? 1 : 0;
		}
	}
}
void preempt() // g_arg threads
{
	Thread t[kThreads];
	for (u32 i = 0; i < g_arg; i++) {
		t[i] = thread(spinner, i);
	}
	for (u32 i = 0; i < g_arg; i++) {
		join(t[i]);
	}
	done();
}
// One core, one lock in the host's malloc: whoever is parked with it stops the more urgent for
// good.
void low(u64)
{
	while (__atomic_load_n(&g_over, __ATOMIC_ACQUIRE) == 0) {
		void* p[4];
		for (u32 i = 0; i < 4; i++) {
			p[i] = std::malloc(3000 + 500 * i);
			*static_cast<volatile char*>(p[i]) = 1;
		}
		for (void* q : p) {
			std::free(q);
		}
	}
}
void high(u64) // g_arg times
{
	for (u32 n = 0; n < g_arg; n++) {
		sleep_until(now_ns() + 100'000 + n * 137 % 5000);
		void* p = std::malloc(3000 + n * 16 % 2000);
		*static_cast<volatile char*>(p) = 1;
		std::free(p);
	}
	__atomic_store_n(&g_over, 1, __ATOMIC_RELEASE);
}
void inversion()
{
	// NOLINTNEXTLINE(concurrency-mt-unsafe): the one thread, yet
	(void)mallopt(M_ARENA_MAX, 1);
	const Thread a = thread(low, 0, 100), b = thread(high, 0, 150);
	join(b);
	join(a);
	done();
}

// ---- resume-at ----------------------------------------------------------------------------------

void landed(u64 a0)
{
	exit(a0);
}
u32 g_faulted;
void mender(u64)
{
	for (;;) {
		const kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, g_faults);
		if (r.status != KAOS_OK) {
			return;
		}
		if (++g_faulted > 1) {
			give_up("the fault came again");
		}
		auto* const w = reinterpret_cast<volatile u64*>(g_start->msg_page);
		check(w[KAOS_FAULT_W_ADDRESS] == kHole + 8 && w[KAOS_FAULT_W_KIND] == KAOS_FAULT_UNMAPPED,
		      "the fault's words");
		w[0] = reinterpret_cast<u64>(landed);
		w[1] = w[KAOS_FAULT_W_SP] - 256;
		w[2] = 77;
		(void)call(KAOS_SYS_IPC_REPLY, r.r4, KAOS_VERDICT_RESUME_AT, kaos_meta(3, 0));
	}
}
void faulter(u64)
{
	*reinterpret_cast<volatile u64*>(kHole + 8) = 1;
	give_up("past the fault");
}
void resume_at() // this thread, which has the message page, is the handler
{
	g_faults = made(call(KAOS_SYS_ENDPOINT_CREATE, 0), "an endpoint");
	const kaos_handle_t badge = made(call(KAOS_SYS_BADGE_MINT, g_faults, 1), "a badge");
	check(call(KAOS_SYS_FAULT_BIND, g_start->domain, badge).status == KAOS_OK, "fault_bind");
	const kaos_handle_t t = thread(faulter, 0).h;
	(void)thread(
	    [](u64 x) {
		    check(p1::wait(x) == 77, "the exit code of the mended thread");
		    done();
	    },
	    t);
	mender(0);
	sleep_for_ever();
}

// ---- kill, crash-flush --------------------------------------------------------------------------

void map_and_unmap(u64)
{
	const kaos_handle_t m = made(call(KAOS_SYS_MEM_CREATE, 8), "a memory");
	for (u64 n = 1;; n++) {
		const kaos_sysret r = call(KAOS_SYS_VM_MAP, g_start->domain, m, 0, 8, 0, kFull);
		if (r.status == KAOS_REVOKED) {
			sleep_for_ever(); // the domain is being taken down
		}
		(void)made(r, "vm_map");
		const u64 va = r.r1;
		for (u64 i = 0; i < 8; i++) {
			*reinterpret_cast<volatile u64*>(va + i * kPage) = n;
		}
		unmap(va, 8);
	}
}
void spin_and_allocate(u64)
{
	for (u32 n = 0;; n++) {
		void* p = std::malloc(64 + n % 1000);
		*static_cast<volatile char*>(p) = 1;
		std::free(p);
	}
}
void make_threads(u64)
{
	for (;;) {
		join(thread([](u64) {}, 0));
	}
}
[[noreturn]] void busy()
{
	(void)thread(map_and_unmap, 0);
	(void)thread(spin_and_allocate, 0);
	(void)thread(make_threads, 0);
	(void)thread([](u64) { sleep_for_ever(); }, 0);
	Line() << "probe: busy";
	map_and_unmap(0);
	give_up("the end of ever");
}
[[noreturn]] void abort_() // after g_arg us
{
	(void)thread(map_and_unmap, 0);
	(void)thread(map_and_unmap, 0);
	for (const u64 until = now_ns() + g_arg * 1000; now_ns() < until;) {
	}
	std::abort();
}

// ---- What the sanitizers find
// --------------------------------------------------------------------

[[noreturn]] void leak(bool lose)
{
	auto* kept = static_cast<volatile char*>(std::malloc(1234));
	kept[0] = 1;
	if (lose) {
		kept = nullptr;
	}
	Line() << "probe: selftest=ok";
	(void)call(KAOS_SYS_SIGNAL_WAIT, signal_(), 1);
	std::free(const_cast<char*>(kept));
	give_up("the end of ever");
}
void overrun(u64 by)
{
	auto* p = static_cast<volatile char*>(std::malloc(16));
	p[15 + by] = 1;
	std::free(const_cast<char*>(p));
	done();
}

// Each edge of §4.10's table, from one side's plain write to the other's plain read.
u64 g_data;
kaos_handle_t g_a, g_b;
void sees(const char* what)
{
	check(g_data == 1, what);
	g_data = 2;
}
void raised(u64)
{
	(void)made(call(KAOS_SYS_SIGNAL_WAIT, g_a, 1), "signal_wait");
	sees("a signal's data");
}
void gathered(u64)
{
	kaos_wait_event e{};
	(void)made(call(KAOS_SYS_WAITSET_WAIT, g_b, at(&e), 1), "waitset_wait");
	sees("a set's data");
}
// The one thread's memory is gone, and other memory is in its place.
void maps_there(u64)
{
	const kaos_handle_t m = made(call(KAOS_SYS_MEM_CREATE, 1), "a memory");
	u64 status = KAOS_CONFLICT;
	do { // until the other one has unmapped its own
		sleep_until(now_ns() + 1'000'000);
		status =
		    call(KAOS_SYS_VM_MAP, g_start->domain, m, 0, 1, kHere, u64{kReadWrite} | KAOS_MAP_FIXED)
		        .status;
	} while (status == KAOS_CONFLICT);
	check(status == KAOS_OK, "vm_map");
	*reinterpret_cast<volatile u64*>(kHere) = 2;
}
void called(u64)
{
	const kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, g_a);
	(void)made(r, "ipc_recv");
	if (g_arg == 2) {
		sees("a call's data");
	} else {
		g_data = 1;
	}
	(void)call(KAOS_SYS_IPC_REPLY, r.r4, 0, 0);
}
void edges()
{
	const auto start = [](void (*body)(u64)) {
		(void)thread(body, 0);
		sleep_until(now_ns() + 1'000'000); // it waits by now
	};
	switch (g_arg) {
	case 0:
		g_a = signal_();
		start(raised);
		g_data = 1;
		(void)call(KAOS_SYS_SIGNAL_RAISE, g_a, 1);
		break;
	case 1:
		g_a = signal_();
		g_b = made(call(KAOS_SYS_WAITSET_CREATE), "a set");
		check(call(KAOS_SYS_WAITSET_WATCH, g_b, g_a, 1, 1).status == KAOS_OK, "a watch");
		start(gathered);
		g_data = 1;
		(void)call(KAOS_SYS_SIGNAL_RAISE, g_a, 1);
		break;
	case 2:
	case 3:
		g_a = made(call(KAOS_SYS_ENDPOINT_CREATE, 0), "an endpoint");
		g_b = made(call(KAOS_SYS_BADGE_MINT, g_a, 1), "a badge");
		start(called);
		if (g_arg == 2) {
			g_data = 1;
		}
		(void)made(call_short(KAOS_SYS_IPC_CALL, g_b), "ipc_call");
		if (g_arg == 3) {
			sees("a reply's data");
		}
		break;
	case 4: {
		const kaos_handle_t t =
		    thread([](u64) { sees("a start's data"); }, 0, KAOS_INIT_PRIORITY, false).h;
		g_data = 1;
		(void)call(KAOS_SYS_THREAD_START, t);
		break;
	}
	case 5: {
		const kaos_handle_t m = made(call(KAOS_SYS_MEM_CREATE, 1), "a memory");
		check(
		    call(KAOS_SYS_VM_MAP, g_start->domain, m, 0, 1, kHere, u64{kReadWrite} | KAOS_MAP_FIXED)
		            .status == KAOS_OK,
		    "vm_map");
		(void)thread(maps_there, 0);
		*reinterpret_cast<volatile u64*>(kHere) = 1;
		unmap(kHere, 1);
		break;
	}
	default:
		(void)p1::wait(thread([](u64) { g_data = 1; }, 0).h);
		sees("an exit's data");
		break;
	}
	sleep_until(now_ns() + 5'000'000);
	done();
}
u32 g_lock;
void racer(u64)
{
	for (u32 n = 0; n < 1000; n++) {
		while (g_arg != 0 && __atomic_exchange_n(&g_lock, 1, __ATOMIC_ACQUIRE) != 0) {
			yield();
		}
		*const_cast<volatile u64*>(&g_data) = g_data + 1;
		if (g_arg != 0) {
			__atomic_store_n(&g_lock, 0, __ATOMIC_RELEASE);
		}
		if (n % 100 == 0) {
			yield();
		}
	}
}
void race()
{
	const Thread a = thread(racer, 0), b = thread(racer, 0);
	join(a);
	join(b);
	done();
}

// ---- warp
// ----------------------------------------------------------------------------------------

u32 g_count;
u64 g_order[4];
void timer(u64 n)
{
	sleep_until(now_ns() + n * 20'000'000'000);
	g_order[__atomic_fetch_add(&g_count, 1, __ATOMIC_ACQ_REL)] = n;
}
void timers() // of 60, 40 and 20 s
{
	const u64 before = now_ns();
	Thread t[3];
	for (u64 i = 0; i < 3; i++) {
		t[i] = thread(timer, 3 - i);
	}
	for (const Thread& x : t) {
		join(x);
	}
	check(g_order[0] == 1 && g_order[1] == 2 && g_order[2] == 3, "the order of the timers");
	check(now_ns() - before >= 60'000'000'000, "a timeout that came early");
	done();
}

void call_cost()
{
	constexpr u64 kCalls = 20'000;
	const u64 before = now_ns();
	for (u64 n = 0; n < kCalls; n++) {
		(void)call(KAOS_SYS_CAP_INFO, g_start->domain);
	}
	Line() << "probe: a call takes " << (now_ns() - before) / kCalls << " ns";
	done();
}

// ---- echo: a server, and with a second handle the client of another
// -------------------------------

void ask(u64 rounds)
{
	for (u64 n = 0; n < rounds; n++) {
		const kaos_sysret r = call_short(KAOS_SYS_IPC_CALL, g_handle[1], n);
		if (r.status != KAOS_OK || r.r1 != n + 1) {
			give_up("an echo");
		}
	}
}
void echo() // start words: the endpoint, a badge of the next one (or 0), how many calls to answer
{
	const u64 calls = g_handle[2];
	const Thread client = g_handle[1] != 0 ? thread(ask, calls) : Thread{};
	for (u64 n = 0; n < calls; n++) {
		const kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, g_handle[0]);
		if (r.status != KAOS_OK) {
			give_up("ipc_recv");
		}
		(void)call(KAOS_SYS_IPC_REPLY, r.r4, r.r1 + 1, 0);
	}
	if (client.h != 0) {
		join(client);
	}
	exit(u64{g_bad});
}

} // namespace

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 /*others*/)
{
	g_start = start;
	g_support = support;
	const u64 mode = child_words()[0];
	g_arg = child_words()[1];
	switch (mode) {
	case kFillFlush:
		fill_flush();
		break;
	case kDirty:
		dirty();
	case kMaxMap:
		max_map();
		break;
	case kPrivate:
		private_();
		break;
	case kPreempt:
		preempt();
		break;
	case kInversion:
		inversion();
		break;
	case kResumeAt:
		resume_at();
		break;
	case kBusy:
		busy();
	case kAbort:
		abort_();
	case kLeak:
		leak(true);
	case kClean:
		leak(false);
	case kOverrun:
		overrun(g_arg);
		break;
	case kEdges:
		edges();
		break;
	case kRace:
		race();
		break;
	case kNull:
		*reinterpret_cast<volatile u64*>(g_arg) = 1;
		give_up("past a store to nowhere");
	case kCallCost:
		call_cost();
		break;
	case kTimers:
		timers();
		break;
	default: // a server's first words are its handles
		g_handle = child_words();
		echo();
		break;
	}
	exit(u64{g_bad});
}
