// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Address waits on real cores (LLD-02.9 §8.3 `aw.shared`, LLD-02.5 §8 `qemu.sched.exit-word`): a
// word two domains take turns by, each at an address of its own; a lock that threads sleep on; and
// a thread's exit word, for one that exits and one that is killed.
#include "addrpeer.hpp"
#include "loader.hpp"

#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>

using namespace p1;

const char* const p1::kProgram = "addr";

namespace {

constexpr u32 kTurns = 1000, kLockers = 4, kAdds = 2000;
constexpr u64 kStack = 2 * kPage;

alignas(16) u8 g_stacks[kLockers][kStack];
u32 g_lock; // 0: free, 1: taken, 2: taken, and someone may sleep on it
u64 g_sum;  // the lock's
u32 g_exit[2];

kaos_handle_t thread(u32 n, void (*body)(u64), u64 arg, u32* exit_word = nullptr)
{
	kaos_thread_args a{};
	a.sched = g_start->sched;
	a.pc = reinterpret_cast<u64>(body);
	a.sp = reinterpret_cast<u64>(g_stacks[n] + kStack);
	a.arg0 = arg;
	a.exit_word = reinterpret_cast<u64>(exit_word);
	const kaos_sysret t = call(KAOS_SYS_THREAD_CREATE, g_start->domain, reinterpret_cast<u64>(&a));
	if (t.status != KAOS_OK || call(KAOS_SYS_THREAD_START, t.r1).status != KAOS_OK) {
		give_up("no thread");
	}
	return t.r1;
}

// Franke, Russell and Kirkwood's lock, as Drepper has it.
void lock()
{
	u32 seen = 0;
	if (__atomic_compare_exchange_n(&g_lock, &seen, 1, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
		return;
	}
	while (__atomic_exchange_n(&g_lock, 2, __ATOMIC_ACQUIRE) != 0) {
		(void)addr_wait(&g_lock, 2);
	}
}
void unlock()
{
	if (__atomic_exchange_n(&g_lock, 0, __ATOMIC_RELEASE) == 2) {
		(void)addr_wake(&g_lock, 1);
	}
}
[[noreturn]] void locker(u64)
{
	for (u32 i = 0; i < kAdds; i++) {
		lock();
		const u64 sum = g_sum;
		if (i % 64 == 0) {
			yield(); // so that the others come
		}
		*const_cast<volatile u64*>(&g_sum) = sum + 1;
		unlock();
	}
	exit(0);
}
u64 locked()
{
	kaos_handle_t t[kLockers];
	for (u32 i = 0; i < kLockers; i++) {
		t[i] = thread(i, locker, 0);
	}
	for (const kaos_handle_t h : t) {
		(void)wait(h);
		close(h);
	}
	return g_sum;
}

[[noreturn]] void leaves(u64 deadline)
{
	static u32 never = 0;
	(void)addr_wait(&never, 0, deadline);
	exit(7);
}

// What libroot's wait_for_thread does.
void joins()
{
	for (u32 i = 0; i < 2; i++) {
		const u64 soon = now() * 1'000'000'000 / g_support->timebase_hz + 3'000'000;
		const kaos_handle_t t = thread(0, leaves, i == 0 ? soon : 0, &g_exit[i]);
		if (i == 1) {
			for (u32 n = 0; n < 20; n++) {
				yield();
			}
			check(call(KAOS_SYS_THREAD_CTL, KAOS_THREAD_OP_KILL, t, u64(-9)).status == KAOS_OK,
			      "a kill");
		}
		while (__atomic_load_n(&g_exit[i], __ATOMIC_ACQUIRE) == 0) {
			const u64 s = addr_wait(&g_exit[i], 0).status;
			check(s == KAOS_OK || s == KAOS_WOULD_BLOCK, "a wait for a thread");
		}
		check(wait(t) == (i == 0 ? 7 : -9), "a thread's code");
		close(t);
	}
}

void shared(Loader& l)
{
	const kaos_sysret m = call(KAOS_SYS_MEM_CREATE, 2);
	Child c;
	if (m.status != KAOS_OK || l.load("system/test/addrpeer", KAOS_AUTH_LOG, c) != nullptr) {
		give_up("no peer");
	}
	c.start->word[kShared] =
	    Loader::grant(c, m.r1, u32{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_MAP_WRITE);
	c.start->word[kRounds] = kTurns;
	const u64 at = map(m.r1, 0, 2, kReadWrite);
	if (at == 0) {
		give_up("no memory");
	}
	auto* const word = reinterpret_cast<u32*>(at + kPage) + kTurn;
	check(Loader::start(c, KAOS_INIT_PRIORITY, true), "the peer did not start");
	take_turns(word, 0, kTurns);
	check(Loader::finish(c) == 0, "the peer found something wrong");
	check(*word == 2 * kTurns, "the turns");
	unmap(at, 2);
	check(addr_wait(word, 0).status == KAOS_BAD_ADDRESS, "a wait where nothing is mapped");
	check(addr_wake(word, 0).status == KAOS_BAD_ADDRESS, "a wake where nothing is mapped");
	close(m.r1);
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
	shared(l);
	const u64 sum = locked();
	joins();
	Line() << "addr: turns=" << kTurns << " sum=" << sum << " joined=" << g_exit[0] + g_exit[1]
	       << " selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	exit(g_bad);
}
