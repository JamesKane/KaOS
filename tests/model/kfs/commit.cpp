// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// kfs.commit (LLD-06.4 §6, §8): a writer, the commit thread, a disk with a volatile cache, and
// a power cut at any step. Three groups of two blocks, three transactions: the first is on the
// disk at the start. After the cut, for every set of loose writes that the disk may have kept,
// the mount rule must find a transaction whose blocks all have its contents, and not one older
// than a SYNC that returned.
//
// The steps are the engine's (system/libs/kfs/src/commit.cpp): write the nodes to free places,
// wait for them, FLUSH, the superblock with FUA to the pair that the transaction before did not
// use, then tell the waiters, and only then let the places of the tree before be used.
#include "../harness.hpp"

#include <cstdint>
#include <cstdio>
#include <kaos/check/checker.hpp>
#include <string>

namespace {

namespace ck = kaos::check;
using kaos::check::Model;
using kaos::check::Result;
using kaos::model::Case;
using u64 = std::uint64_t;

constexpr unsigned kGroups = 3, kPerGroup = 2, kBlocks = kGroups * kPerGroup;
constexpr u64 kTorn = ~u64{0};
constexpr u64 kLast = 3; // transactions 2 and 3 are made

enum Flaw : unsigned {
	kNone,
	kFreeEarly,  // T's tree goes where the tree before T is
	kNoGrace,    // the places T freed are used as soon as T is durable
	kNoFlush,    // no FLUSH before the superblock
	kSamePair,   // every superblock to one pair
	kFlushEarly, // FLUSH sent before the last write completed
	kSyncEarly,  // the waiters are told after the FLUSH, before the superblock
};

struct State {
	// The disk. A block holds the number of the transaction that wrote it.
	u64 durable[kBlocks];
	u64 cache[kBlocks];  // completed, not flushed; 0: nothing
	u64 flight[kBlocks]; // sent, not completed; 0: nothing
	u64 super[2];        // the two pairs: a transaction, 0 or kTorn. Written with FUA.
	// The engine.
	u64 group_of[kLast + 1]; // where a transaction's tree is (on the disk: in its superblock)
	u64 ops_of[kLast + 1];   // how many operations it holds
	u64 usable[kGroups];
	u64 ops;      // done by the writer
	u64 synced;   // the commit thread's word to the waiters
	u64 returned; // the SYNC that returned: what the writer was promised
};
State g;
Flaw g_flaw;
u64 g_lost_flush; // the disk says that this transaction's FLUSH is done, and does nothing

constexpr int kSent = 0, kCompleted = 1, kWanted = 2, kSynced = 3;

unsigned pair_of(u64 txn)
{
	return g_flaw == kSamePair ? 1 : unsigned(txn & 1);
}

// The mount rule on one disk image: the newest valid superblock; its tree is read whole; if it
// is not there, one step back. 0: no transaction is whole. `foreign`: a block of a tree that
// was looked at had a newer transaction's contents.
u64 mount(const u64* blocks, bool& foreign, bool& none)
{
	u64 newest = 0, before = 0;
	for (const u64 s : g.super) {
		if (s != 0 && s != kTorn) {
			if (s > newest) {
				before = newest;
				newest = s;
			} else if (s > before) {
				before = s;
			}
		}
	}
	none = newest == 0;
	for (const u64 txn : {newest, before}) {
		if (txn == 0) {
			continue;
		}
		bool whole = true;
		for (unsigned i = 0; i < kPerGroup; i++) {
			const u64 there = blocks[g.group_of[txn] * kPerGroup + i];
			whole = whole && there == txn;
			foreign = foreign || there > txn;
		}
		if (whole) {
			return txn;
		}
	}
	return 0;
}

// The power is cut now. Every loose write is there or not, each for itself.
void power_cut()
{
	unsigned choices[kBlocks];
	u64 states = 1;
	for (unsigned b = 0; b < kBlocks; b++) {
		choices[b] = 1 + (g.cache[b] != 0 ? 1 : 0) + (g.flight[b] != 0 ? 1 : 0);
		states *= choices[b];
	}
	for (u64 n = 0; n < states; n++) {
		u64 blocks[kBlocks];
		u64 rest = n;
		bool all_durable = true;
		for (unsigned b = 0; b < kBlocks; b++) {
			const unsigned pick = unsigned(rest % choices[b]);
			rest /= choices[b];
			blocks[b] = pick == 0                      ? g.durable[b]
			            : pick == 1 && g.cache[b] != 0 ? g.cache[b]
			                                           : g.flight[b];
			all_durable = all_durable && pick == 0;
		}
		bool foreign = false, none = false;
		const u64 txn = mount(blocks, foreign, none);
		ck::expect(!none, "a torn superblock, and none before it");
		if (g_lost_flush != 0) {
			// A disk that lost a flush: the step back must find the transaction before, whole.
			ck::expect(txn != 0 || !foreign, "the step back finds foreign contents");
			ck::expect(txn != 0, "no transaction is whole");
			continue;
		}
		u64 newest = 0;
		for (const u64 s : g.super) {
			newest = s != kTorn && s > newest ? s : newest;
		}
		ck::expect(txn == newest || !foreign, "the mounted tree has foreign contents");
		ck::expect(txn == newest, "a superblock without its nodes");
		ck::expect(g.ops_of[txn] >= g.returned, "a durable write is gone");
		(void)all_durable;
	}
}

void commit(u64 txn)
{
	ck::kernel_wait_above(kWanted, std::int64_t(txn) - 2);
	ck::step("close");
	g.ops_of[txn] = g.ops;
	// Free places for the tree: the first usable group.
	unsigned group = 0;
	while (group < kGroups && g.usable[group] == 0) {
		group++;
	}
	const unsigned old = unsigned(g.group_of[txn - 1]);
	if (g_flaw == kFreeEarly) {
		group = old;
	}
	g.usable[group] = 0;
	g.group_of[txn] = group;
	for (unsigned i = 0; i < kPerGroup; i++) {
		ck::step("write a node");
		g.flight[group * kPerGroup + i] = txn;
		ck::kernel_add(kSent);
	}
	if (g_flaw != kFlushEarly) {
		ck::kernel_wait_above(kCompleted, std::int64_t(txn - 1) * kPerGroup - 1);
	}
	if (g_flaw != kNoFlush) {
		ck::step("flush");
		if (txn != g_lost_flush) {
			for (unsigned b = 0; b < kBlocks; b++) {
				if (g.cache[b] != 0) {
					g.durable[b] = g.cache[b];
					g.cache[b] = 0;
				}
			}
		}
	}
	if (g_flaw == kSyncEarly) {
		ck::step("tell the waiters");
		g.synced = g.ops_of[txn];
		ck::kernel_add(kSynced);
	}
	ck::step("superblock: sent");
	g.super[pair_of(txn)] = kTorn; // a cut now leaves it in part
	ck::step("superblock: there");
	g.super[pair_of(txn)] = txn;
	// Durable. What the transaction before this one freed may be used now: no mount goes back
	// to the tree that was there.
	ck::step("durable");
	if (txn >= 3) {
		g.usable[g.group_of[txn - 2]] = 1;
	}
	if (g_flaw == kNoGrace) {
		g.usable[old] = 1;
	}
	if (g_flaw != kSyncEarly) {
		g.synced = g.ops_of[txn];
		ck::kernel_add(kSynced);
	}
}

Result run(Flaw flaw, u64 lost_flush)
{
	g_flaw = flaw;
	g_lost_flush = lost_flush;
	Model m;
	m.name = "kfs.commit";
	m.counters = 4;
	m.folded = {std::as_bytes(std::span(&g, 1))};
	m.reset = [] {
		g = {};
		g.durable[0] = g.durable[1] = 1; // transaction 1 in group 0
		g.super[pair_of(1)] = 1;
		g.usable[1] = g.usable[2] = 1;
	};
	m.threads = {[] { // the writer: an operation, SYNC, and again
		             for (u64 n = 1; n < kLast; n++) {
			             ck::step("an operation");
			             g.ops = n;
			             ck::kernel_add(kWanted);
			             ck::kernel_wait_above(kSynced, std::int64_t(n) - 1);
			             ck::step("SYNC returns");
			             ck::expect(g.synced >= n, "SYNC returned for less than was asked");
			             g.returned = n;
		             }
	             },
	             [] { // the commit thread
		             for (u64 txn = 2; txn <= kLast; txn++) {
			             commit(txn);
		             }
	             },
	             [] { // the disk: writes complete, each when it likes, into the cache
		             for (std::int64_t n = 0; n < std::int64_t((kLast - 1) * kPerGroup); n++) {
			             ck::kernel_wait_above(kSent, n);
			             ck::step("a write completes");
			             for (unsigned b = 0; b < kBlocks; b++) {
				             if (g.flight[b] != 0) {
					             g.cache[b] = g.flight[b];
					             g.flight[b] = 0;
					             break;
				             }
			             }
			             ck::kernel_add(kCompleted);
		             }
	             },
	             [] {
		             ck::step("the power is cut");
		             power_cut();
	             }};
	return kaos::check::check(m);
}

using E = Case::Expect;
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const Case kCases[] = {
    {"kfs.commit", E::pass, [] { return run(kNone, 0); }, nullptr, true},
    {"kfs.commit.lost-flush-2", E::pass, [] { return run(kNone, 2); }, nullptr, true},
    {"kfs.commit.lost-flush-3", E::pass, [] { return run(kNone, 3); }, nullptr, true},
    {"kfs.commit.flaw.free-early", E::flaw, [] { return run(kFreeEarly, 0); },
	 "the mounted tree has foreign contents"},
    {"kfs.commit.flaw.no-grace", E::flaw, [] { return run(kNoGrace, 2); },
	 "the step back finds foreign contents"},
    {"kfs.commit.flaw.no-flush", E::flaw, [] { return run(kNoFlush, 0); },
	 "a superblock without its nodes"},
    {"kfs.commit.flaw.same-pair", E::flaw, [] { return run(kSamePair, 0); },
	 "a torn superblock, and none before it"},
    {"kfs.commit.flaw.flush-early", E::flaw, [] { return run(kFlushEarly, 0); },
	 "a superblock without its nodes"},
    {"kfs.commit.flaw.sync-early", E::flaw, [] { return run(kSyncEarly, 0); },
	 "a durable write is gone"},
};

} // namespace

int main(int argc, char** argv)
{
	try {
		return kaos::model::run_cases(argc, argv, kCases);
	} catch (...) {
		std::fputs("kfs.commit: an exception ended the run\n", stderr);
		return 2;
	}
}
