// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The litmus runner (LLD-01.3 §8.2): every tests/litmus/*.litmus on every pair of harts at once, a
// thread on each. A round is a batch of instances of one test, each side doing its half of all of
// them from a start that differs by a random few turns; then the outcomes are counted. An outcome
// that EXPECTED forbids is a failure. One that it allows, seen or not, is for RESULTS.md.
#include "p1.hpp"

#include <kaos/abi/structs.h>

using namespace p1;

const char* const p1::kProgram = "litmus";

struct Want {
	u64 hart, reg, value;
};
struct Test {
	const char* name;
	void (*half[2])(void* instances, u64 count, void* results, u64 turns);
	u64 forbidden;
	Want want[2];
};
extern "C" const Test litmus_tests[]; // generate.py's
extern "C" const u64 litmus_count;

namespace {

constexpr u32 kMaxCores = 8, kMaxTests = 16;
constexpr u32 kBatch = 512;
constexpr u32 kRounds = KAOS_LITMUS_RUNS / kBatch + 1;
constexpr u64 kStack = 4 * kPage;
constexpr u32 kSpins = 1 << 16;

struct Instance {
	alignas(64) u64 a;
	alignas(64) u64 b;
};
struct alignas(kPage) Pair {
	Instance at[kBatch];
	u64 result[2][kBatch][2];
	alignas(64) u32 arrived;
	alignas(64) u32 turn;
	u64 seen[kMaxTests];
};

Pair g_pairs[kMaxCores / 2];
alignas(16) u8 g_stacks[kMaxCores][kStack];
kaos_handle_t g_handles[kMaxCores];
u32 g_threads;
u32 g_cores; // a bit for each core a thread was on
u32 g_apart; // rounds sampled with the pair on two cores
u32 g_sampled;

void meet(Pair& p)
{
	const u32 turn = __atomic_load_n(&p.turn, __ATOMIC_ACQUIRE);
	if (__atomic_add_fetch(&p.arrived, 1, __ATOMIC_ACQ_REL) == 2) {
		__atomic_store_n(&p.arrived, 0, __ATOMIC_RELAXED);
		__atomic_store_n(&p.turn, turn + 1, __ATOMIC_RELEASE);
		return;
	}
	for (u32 n = 1; __atomic_load_n(&p.turn, __ATOMIC_ACQUIRE) == turn; n++) {
		if (n % kSpins == 0) {
			yield(); // both may be on one core
		}
	}
}

u64 count(const Pair& p, const Test& t)
{
	u64 n = 0;
	for (u32 i = 0; i < kBatch; i++) {
		bool all = true;
		for (const Want& w : t.want) {
			all = all && p.result[w.hart][i][w.reg] == w.value;
		}
		n += all ? 1 : 0;
	}
	return n;
}

void run(u32 me)
{
	Pair& p = g_pairs[me / 2];
	const u32 side = me % 2;
	u64 random = 0x9E37'79B9'7F4A'7C15 * (me + 1);
	(void)spread(me, g_threads, g_handles[me]);
	for (u64 t = 0; t < litmus_count; t++) {
		const Test& test = litmus_tests[t];
		for (u32 round = 0; round < kRounds; round++) {
			random ^= random << 13;
			random ^= random >> 7;
			random ^= random << 17;
			meet(p);
			test.half[side](p.at, kBatch, p.result[side], random % 64);
			meet(p);
			if (side == 0) {
				p.seen[t] += count(p, test);
			} else {
				for (Instance& i : p.at) {
					i.a = 0;
					i.b = 0;
				}
			}
			if (side == 0 && round % 256 == 0) {
				const u32 here = core_of(g_handles[me]), there = core_of(g_handles[me + 1]);
				__atomic_fetch_or(&g_cores, 1U << here | 1U << there, __ATOMIC_RELAXED);
				__atomic_fetch_add(&g_apart, here != there ? 1 : 0, __ATOMIC_RELAXED);
				__atomic_fetch_add(&g_sampled, 1, __ATOMIC_RELAXED);
			}
		}
	}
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
	const u32 cores = support->cores_online < kMaxCores ? support->cores_online : kMaxCores;
	const u32 threads = g_threads = cores / 2 * 2;
	if (threads == 0 || litmus_count > kMaxTests) {
		give_up("no pair of cores");
	}
	g_handles[0] = start->thread;
	for (u32 i = 1; i < threads; i++) {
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
	for (u32 i = 1; i < threads; i++) {
		check(call(KAOS_SYS_THREAD_START, g_handles[i]).status == KAOS_OK, "thread_start");
	}
	run(0);
	for (u32 i = 1; i < threads; i++) {
		(void)wait(g_handles[i]);
	}
	for (u64 t = 0; t < litmus_count; t++) {
		const Test& test = litmus_tests[t];
		u64 seen = 0;
		for (u32 i = 0; i < threads / 2; i++) {
			seen += g_pairs[i].seen[t];
		}
		Line() << "litmus: " << test.name << " runs=" << u64{kRounds} * kBatch * (threads / 2)
		       << " seen=" << seen << (test.forbidden != 0 ? " forbidden" : " allowed");
		check(test.forbidden == 0 || seen == 0, "a forbidden outcome");
	}
	check(g_apart * u64{10} >= g_sampled * u64{9}, "the pairs were not on two cores each");
	Line() << "litmus: tests=" << litmus_count << " harts=" << threads
	       << " cores=" << u64(__builtin_popcount(g_cores)) << " apart=" << g_apart << "/"
	       << g_sampled << " selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	exit(g_bad);
}
