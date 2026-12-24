// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-12.5 §8 `sim.states`: for small runs the set of states after a power cut is the one
// written out here by hand.
#include "blocksim.hpp"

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
