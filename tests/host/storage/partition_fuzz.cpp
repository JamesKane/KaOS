// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.2 §8 `fs.fuzz.gpt`: a disk whose table is the input. The first bytes say how large the
// disk is and which checksums are made right, so that the checks behind them are reached. What is
// told must be inside the disk.
#include "partition_fixture.hpp"

#include <memory>

using namespace partition_fixture;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
	if (size < 4) {
		return 0;
	}
	const uint32_t block = uint32_t{512} << (data[0] % 4U);
	const uint64_t blocks = 70 + data[1] % 64;
	const uint8_t fix = data[2];
	Disk d(block, blocks);
	// The input is the start of the disk, and again its end.
	const size_t n = std::min(size - 3, d.bytes.size());
	std::memcpy(d.bytes.data(), data + 3, n);
	const size_t tail = std::min<size_t>(n, size_t{34} * block);
	std::memcpy(d.bytes.data() + d.bytes.size() - tail, data + 3, tail);
	for (const uint64_t at : {uint64_t{1}, blocks - 1}) {
		uint8_t* h = d.at(at);
		if ((fix & 1) != 0) {
			std::copy_n("EFI PART", 8, h);
			put32(h + 8, 0x00010000);
			put64(h + 24, at);
		}
		if ((fix & 2) != 0) {
			put32(h + 12, 92);
		}
		if ((fix & 4) != 0) { // the table's checksum, if its numbers are a table's at all
			uint64_t table = 0;
			uint32_t entries = 0, entry = 0;
			std::memcpy(&table, h + 72, 8);
			std::memcpy(&entries, h + 80, 4);
			std::memcpy(&entry, h + 84, 4);
			const uint64_t bytes = uint64_t{entries} * entry;
			if (table < blocks && bytes <= (blocks - table) * block) {
				put32(h + 88, crc32({d.at(table), bytes}));
			}
		}
		if ((fix & 8) != 0) {
			d.seal(at);
		}
	}
	const auto t = std::make_unique<Table>();
	if (!look(d, block, blocks, *t)) {
		return 0;
	}
	if (t->count > kMax) {
		__builtin_trap();
	}
	for (uint32_t i = 0; i < t->count; i++) {
		const Entry& e = t->entries[i];
		if (e.count == 0 || e.first >= blocks || e.count > blocks - e.first || e.name_size > 108) {
			__builtin_trap();
		}
	}
	return 0;
}
