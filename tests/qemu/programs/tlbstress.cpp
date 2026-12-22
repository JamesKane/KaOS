// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// tlb_stress (LLD-01.5 §8): one thread on every core, all in one domain. In each round half of
// them at once map fresh memory, each at its own addresses, and write their patterns; all read
// all of it, so that each core's TLB has it; then it is unmapped. The next round has other frames
// at the same addresses: a core that kept a translation reads an old pattern, or another's. The
// other half only read, without a call, for four rounds: a core that unmaps fences for itself.
#include "p1.hpp"

#include <kaos/abi/structs.h>

using namespace p1;

const char* const p1::kProgram = "tlbstress";

namespace {

constexpr u32 kMaxCores = 8;
constexpr u32 kRounds = 120;
constexpr u64 kBase = 0x4000'0000, kSpan = u64{2} << 20; // each thread's own table frame
// By address, and past the point where the whole ASID goes (LLD-01.5 §4.5).
constexpr u64 kPages[] = {1, 3, 16, 80};
constexpr u64 kStack = 4 * kPage;
constexpr u32 kSpins = 1 << 16;

alignas(16) u8 g_stacks[kMaxCores][kStack];
kaos_handle_t g_handles[kMaxCores]; // the first is this program's own thread
u32 g_threads;
u32 g_arrived, g_turn;
u32 g_stale; // pages with something else in them
u64 g_reads;
u32 g_cores;   // a bit for each core a thread was on
u32 g_refused; // calls

constexpr u64 pattern(u32 round, u32 who, u64 page)
{
	return (u64{round} << 32 | u64{who} << 16 | page) * 0x9E37'79B9'7F4A'7C15 | 1;
}
constexpr u64 pages_in(u32 round, u32 who) // 0: it only reads
{
	if ((round / 4 + who) % 2 != 0) {
		return 0;
	}
	return kPages[(round + who / 2) % (sizeof(kPages) / sizeof(kPages[0]))];
}
// Not at the same place in each span: a TLB indexed by the low bits, as QEMU's is, would drop one
// thread's pages for the next one's.
u64 address(u32 who, u64 page)
{
	return kBase + who * (kSpan + 40 * kPage) + page * kPage;
}

// Every thread arrives before any goes on. It spins first: a yield may run a kernel thread, whose
// address space QEMU empties its TLB for, and with it what a missing fence left there.
void barrier()
{
	const u32 turn = __atomic_load_n(&g_turn, __ATOMIC_ACQUIRE);
	if (__atomic_add_fetch(&g_arrived, 1, __ATOMIC_ACQ_REL) == g_threads) {
		__atomic_store_n(&g_arrived, 0, __ATOMIC_RELAXED);
		__atomic_store_n(&g_turn, turn + 1, __ATOMIC_RELEASE);
		return;
	}
	for (u32 n = 1; __atomic_load_n(&g_turn, __ATOMIC_ACQUIRE) == turn; n++) {
		if (n % kSpins == 0) {
			yield(); // two of them may be on one core
		}
	}
}
void must(u64 status)
{
	if (status != KAOS_OK) {
		__atomic_fetch_add(&g_refused, 1, __ATOMIC_RELAXED);
	}
}

void note_core(u32 me)
{
	kaos_thread_info info{};
	must(call(KAOS_SYS_THREAD_INFO, g_handles[me], reinterpret_cast<u64>(&info)).status);
	__atomic_fetch_or(&g_cores, 1U << info.last_core, __ATOMIC_RELAXED);
}

void map_round(u32 me, u32 round, u64 pages)
{
	const kaos_sysret m = call(KAOS_SYS_MEM_CREATE, pages);
	must(m.status);
	must(call(KAOS_SYS_VM_MAP, g_start->domain, m.r1, 0, pages, address(me, 0),
	          u64{kReadWrite} | KAOS_MAP_FIXED)
	         .status);
	must(call(KAOS_SYS_CAP_CLOSE, m.r1).status);
	if (__atomic_load_n(&g_refused, __ATOMIC_RELAXED) == 0) {
		for (u64 p = 0; p < pages; p++) {
			*reinterpret_cast<volatile u64*>(address(me, p)) = pattern(round, me, p);
		}
	}
}

void run(u32 me)
{
	u64 reads = 0;
	for (u32 round = 0; round < kRounds; round++) {
		const u64 pages = pages_in(round, me);
		if (pages != 0) {
			map_round(me, round, pages);
		}
		barrier();
		if (__atomic_load_n(&g_refused, __ATOMIC_RELAXED) != 0) {
			break; // each of them sees the same: nothing changes it before the next barrier
		}
		for (u32 i = 0; i < g_threads; i++) {
			const u32 who = (me + i) % g_threads;
			for (u64 p = 0; p < pages_in(round, who); p++, reads++) {
				if (*reinterpret_cast<volatile u64*>(address(who, p)) != pattern(round, who, p)) {
					__atomic_fetch_add(&g_stale, 1, __ATOMIC_RELAXED);
				}
			}
		}
		barrier();
		if (pages != 0) {
			note_core(me);
			must(call(KAOS_SYS_VM_UNMAP, g_start->domain, address(me, 0), pages).status);
		}
		barrier();
	}
	__atomic_fetch_add(&g_reads, reads, __ATOMIC_RELAXED);
}

[[noreturn]] void body(u64 me)
{
	run(u32(me));
	exit(0);
}

} // namespace

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 /*others*/)
{
	g_start = start;
	g_support = support;
	g_threads = support->cores_online < kMaxCores ? support->cores_online : kMaxCores;
	g_handles[0] = start->thread;
	const u64 before = frames_used();
	for (u32 i = 1; i < g_threads; i++) {
		kaos_thread_args args{};
		args.sched = start->sched;
		args.pc = reinterpret_cast<u64>(&body);
		args.sp = reinterpret_cast<u64>(g_stacks[i] + kStack);
		args.arg0 = i;
		const kaos_sysret t =
		    call(KAOS_SYS_THREAD_CREATE, start->domain, reinterpret_cast<u64>(&args));
		if (t.status != KAOS_OK) {
			give_up("no thread");
		}
		g_handles[i] = t.r1;
	}
	for (u32 i = 1; i < g_threads; i++) {
		check(call(KAOS_SYS_THREAD_START, g_handles[i]).status == KAOS_OK, "thread_start");
	}
	run(0);
	for (u32 i = 1; i < g_threads; i++) {
		(void)wait(g_handles[i]);
		close(g_handles[i]);
	}
	check(g_refused == 0, "a call was refused");
	check(g_stale == 0, "a stale translation");
	// The stacks' pages and the tables of the addresses used stay. The rounds' memory comes back,
	// on the reclaim threads: 10 s for it.
	const u64 end = now() + 10 * support->timebase_hz;
	u64 kept = frames_used() - before;
	while (kept >= u64{g_threads} * 8 && now() < end) {
		yield();
		kept = frames_used() - before;
	}
	check(kept < u64{g_threads} * 8, "frames were kept");
	Line() << "tlbstress: threads=" << g_threads << " cores=" << u64(__builtin_popcount(g_cores))
	       << " rounds=" << kRounds << " reads=" << g_reads << " stale=" << g_stale
	       << " kept=" << kept << " selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	exit(g_bad);
}
