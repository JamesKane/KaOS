// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-12.5 §8 `sim.states`: for small runs the set of states after a power cut is the one
// written out here by hand; and `sim.oracle`: the judgement of a file system that is wrong in
// five known ways.
#include "blocksim.hpp"
#include "oracle.hpp"

#include <array>
#include <kaos/ktest/ktest.hpp>
#include <set>

using namespace kaos::kfs;
using namespace kaos::test;

namespace {

constexpr u64 kUnits = 64;

struct Sim {
	BlockSim disk{{.units = kUnits, .seed = 1, .in_order = true}};
	u32 id = 1;
	std::vector<u8> buffers[16];

	u32 write(u64 unit, char letter, u32 units = 1, bool fua = false)
	{
		buffers[id].assign(std::size_t{units} * 512, u8(letter));
		disk.submit({.id = id,
		             .op = BlockRequest::Write,
		             .fua = fua,
		             .first = unit,
		             .units = units,
		             .data = buffers[id].data()});
		return id++;
	}
	void flush() { disk.submit({.id = id++, .op = BlockRequest::Flush}); }
	void done(unsigned n = 1)
	{
		BlockCompletion c;
		for (unsigned i = 0; i < n; i++) {
			disk.next(c);
		}
	}
	// Each state as the first byte of units 0 to 3, '.' for nothing.
	std::set<std::string> states(bool cache = true)
	{
		std::set<std::string> all;
		const std::vector<u8> start(kUnits * 512, 0);
		CutOptions options;
		options.cache = cache;
		for_each_state(start, disk.run(), options, [&](const DiskState& s) {
			std::string text;
			for (u64 unit = 0; unit < 4; unit++) {
				u8 bytes[512];
				s.read(unit, 1, bytes);
				text.push_back(bytes[0] != 0 ? char(bytes[0]) : '.');
			}
			all.insert(text);
			return true;
		});
		return all;
	}
};

using States = std::set<std::string>;

} // namespace

KTEST_CASE(sim_states, loose_writes_have_no_order)
{
	// Two writes, both completed, no flush: any subset, whatever order they completed in.
	Sim s;
	s.write(0, 'A');
	s.write(1, 'B');
	s.done(2);
	CHECK(s.states() == States({"....", "A...", ".B..", "AB.."}));
}

KTEST_CASE(sim_states, flush)
{
	// A flush makes durable what had completed before it was sent, and nothing else.
	Sim s;
	s.write(0, 'A');
	s.done();
	s.write(1, 'B'); // not completed when the flush is sent
	s.flush();
	s.done(2);
	s.write(2, 'C');
	s.done();
	CHECK(s.states() == States({"....", "A...", ".B..", "AB..", "A.C.", "ABC."}));
}

KTEST_CASE(sim_states, fua_and_overwrite)
{
	// FUA is durable when it completes. Two loose writes of one place: either may be the last.
	Sim s;
	s.write(0, 'A', 1, true);
	s.done();
	s.write(0, 'X');
	s.write(1, 'B');
	s.done(2);
	CHECK(s.states() == States({"....", "A...", "X...", "AB..", "XB.."}));
}

KTEST_CASE(sim_states, torn)
{
	// A write of several units may be there in part: old and new units, never other bytes.
	Sim s;
	s.write(0, 'A', 4);
	s.done();
	const States all = s.states();
	CHECK(all.contains("....") && all.contains("AAAA") && all.contains("AA..") &&
	      all.contains("..AA"));
	for (const std::string& state : all) {
		CHECK(state.find_first_not_of("A.") == std::string::npos);
	}
}

KTEST_CASE(sim_states, no_cache)
{
	// Without a volatile cache a completed write is there.
	Sim s;
	s.write(0, 'A');
	s.done();
	s.write(1, 'B');
	CHECK(s.states(false) == States({"....", "A...", "AB.."}));
}

// LLD-12.5 §8 `sim.oracle`: a file system that is only a log. It holds eight numbers. A
// transaction is two of them: a page of contents (units 1 and 2 of its place) and then a head
// (units 3 and 4, with the checksum) that makes it valid. An operation sets one number.
namespace {

enum class Wrong {
	Nothing,
	NoFlush,    // the head is sent while the contents may still be lost
	NoFua,      // the head is only in the disk's cache when the sync returns
	SyncEarly,  // the sync returns before the head has completed
	NoChecksum, // a head of which half is there is taken for a whole one
	WrongPlace, // each second transaction overwrites the one before it
};

using Numbers = std::array<u32, 8>;
struct Put {
	u32 key = 0, value = 0;
};
struct Page {
	Put puts[2];
	u8 rest[1024 - 2 * sizeof(Put)]{};
};
struct Head {
	u64 magic, txn, sum, pad[61];
	u32 page_too[128]; // the second unit: what the first number was set to, once more
};
static_assert(sizeof(Page) == 1024 && sizeof(Head) == 1024);
constexpr u64 kMagic = 0x676F6C2061206D49;

u64 sum_of(const Head& h)
{
	u64 sum = h.txn * 31 + 7;
	for (const u32 v : h.page_too) {
		sum = sum * 1099511628211U + v;
	}
	return sum;
}
u64 place_of(u64 txn, Wrong wrong)
{
	return 4 * (wrong == Wrong::WrongPlace ? txn / 2 : txn);
}

// The run, and the numbers after each operation.
std::vector<Numbers> log_run(BlockSim& disk, Wrong wrong, unsigned txns)
{
	std::vector<Numbers> after{{}};
	std::deque<Page> pages;
	std::deque<Head> heads;
	u32 id = 1;
	unsigned open = 0;
	const auto wait = [&] {
		for (BlockCompletion c; open > 0; open--) {
			disk.next(c);
		}
	};
	const auto write = [&](u64 unit, const void* data, bool fua) {
		disk.submit({.id = id++,
		             .op = BlockRequest::Write,
		             .fua = fua,
		             .first = unit,
		             .units = 2,
		             .data = static_cast<u8*>(const_cast<void*>(data))});
		open++;
	};
	for (u64 txn = 0; txn < txns; txn++) {
		Page& page = pages.emplace_back();
		Head& head = heads.emplace_back();
		for (u32 i = 0; i < 2; i++) {
			page.puts[i] = {.key = u32(txn * 3 + i) % 8, .value = u32(txn * 2 + i + 1)};
			after.push_back(after.back());
			after.back()[page.puts[i].key] = page.puts[i].value;
		}
		head.magic = kMagic;
		head.txn = txn;
		std::fill(std::begin(head.page_too), std::end(head.page_too), page.puts[0].value);
		head.sum = sum_of(head);
		disk.mark(Promise::closed_mark(txn + 1, after.size() - 1));
		write(place_of(txn, wrong), &page, false);
		if (wrong != Wrong::NoFlush) {
			wait();
			disk.submit({.id = id++, .op = BlockRequest::Flush});
			open++;
			wait();
		}
		write(place_of(txn, wrong) + 2, &head, wrong != Wrong::NoFua);
		if (wrong == Wrong::SyncEarly) {
			disk.mark(Promise::synced_mark(after.size() - 1));
		}
		wait();
		disk.mark(Promise::synced_mark(after.size() - 1));
	}
	return after;
}

// The mount: all transactions from the first on whose heads are valid. How many?
u64 log_mount(const DiskState& s, Wrong wrong, unsigned txns, Numbers& out)
{
	u64 found = 0;
	for (u64 txn = 0; txn < txns; txn++) {
		Page page{};
		Head head{};
		s.read(place_of(txn, wrong), 2, reinterpret_cast<u8*>(&page));
		s.read(place_of(txn, wrong) + 2, 2, reinterpret_cast<u8*>(&head));
		if (head.magic != kMagic || (wrong != Wrong::WrongPlace && head.txn != txn) ||
		    (wrong != Wrong::NoChecksum && head.sum != sum_of(head))) {
			break;
		}
		found = std::max(found, head.txn + 1);
		out[page.puts[0].key] = head.page_too[0];
		out[page.puts[1].key] = page.puts[1].value;
	}
	return found;
}

// The first thing that the oracle has against it.
std::string log_judged(Wrong wrong, u64 seed, u64& states)
{
	constexpr unsigned kTxns = 5;
	BlockSim disk({.units = kUnits, .seed = seed});
	const std::vector<Numbers> after = log_run(disk, wrong, kTxns);
	std::string bad;
	CutOptions options;
	options.seed = seed;
	options.tear_too = [](const Event& e) { return e.first % 4 == 2; };
	for_each_state(std::vector<u8>(kUnits * 512, 0), disk.run(), options, [&](const DiskState& s) {
		states++;
		Numbers numbers{};
		u64 ops = 0;
		const u64 txn = log_mount(s, wrong, kTxns, numbers);
		bad = Promise::before(disk.run().events, s.cut).judge(txn, after.size() - 1, ops);
		if (bad.empty() && numbers != after[ops]) {
			bad = "not the state after its operations";
		}
		return bad.empty();
	});
	return bad;
}

} // namespace

KTEST_CASE(sim_oracle, a_log_and_five_errors)
{
	u64 states = 0;
	CHECK(log_judged(Wrong::Nothing, kt_.seed, states).empty());
	CHECK(states > 30);
	const auto says = [&](Wrong wrong, const char* what) {
		const std::string bad = log_judged(wrong, kt_.seed, states);
		CHECK_MSG(!bad.empty() && bad.starts_with(what), what);
	};
	says(Wrong::NoFlush, "not the state");
	says(Wrong::NoFua, "a sync had returned");
	says(Wrong::SyncEarly, "a sync had returned");
	says(Wrong::NoChecksum, "not the state");
	says(Wrong::WrongPlace, ""); // which of the two it is depends on the cut
}
