// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Disks in memory with partition tables, for the tests of the reader (LLD-06.2 §8).
#pragma once

#include <algorithm>
#include <cstring>
#include <kaos/partition/partition.hpp>
#include <string>
#include <vector>

namespace partition_fixture {

using namespace kaos::partition;

struct Part {
	uint64_t first = 0, last = 0;
	std::u16string name;
	uint8_t type = 1; // the first byte of its type GUID; 0: an empty entry
};

inline void put32(uint8_t* p, uint32_t v)
{
	std::memcpy(p, &v, 4);
}
inline void put64(uint8_t* p, uint64_t v)
{
	std::memcpy(p, &v, 8);
}

class Disk final : public Reader
{
  public:
	Disk(uint32_t block, uint64_t blocks) : block(block), blocks(blocks), bytes(block * blocks) {}
	bool read(uint64_t first, uint32_t count, std::span<uint8_t> to) override
	{
		reads++;
		if (first >= blocks || count > blocks - first || to.size() != size_t{count} * block ||
		    first == bad) {
			return false;
		}
		if (!to.empty()) { // an empty span may have no address
			std::memcpy(to.data(), bytes.data() + first * block, to.size());
		}
		return true;
	}
	uint8_t* at(uint64_t n) { return bytes.data() + n * block; }

	// One copy of the table: its header at `header`, its entries from `table`.
	void gpt_copy(const std::vector<Part>& parts, uint64_t header, uint64_t table,
	              uint32_t entries = 128, uint32_t entry_size = 128)
	{
		uint8_t* t = at(table);
		std::memset(t, 0, size_t{entries} * entry_size);
		for (size_t i = 0; i < parts.size(); i++) {
			uint8_t* e = t + i * entry_size;
			if (parts[i].type == 0) {
				continue;
			}
			e[0] = parts[i].type;
			e[16] = uint8_t(i + 1);
			put64(e + 32, parts[i].first);
			put64(e + 40, parts[i].last);
			for (size_t c = 0; c < parts[i].name.size() && c < 36; c++) {
				e[56 + c * 2] = uint8_t(parts[i].name[c]);
				e[57 + c * 2] = uint8_t(parts[i].name[c] >> 8);
			}
		}
		uint8_t* h = at(header);
		std::memset(h, 0, block);
		std::copy_n("EFI PART", 8, h);
		put32(h + 8, 0x00010000);
		put32(h + 12, 92);
		put64(h + 24, header);
		put64(h + 32, header == 1 ? blocks - 1 : 1);
		put64(h + 40, first_usable());
		put64(h + 48, last_usable());
		h[56] = 0xD1;
		put64(h + 72, table);
		put32(h + 80, entries);
		put32(h + 84, entry_size);
		put32(h + 88, crc32({t, size_t{entries} * entry_size}));
		seal(header);
	}
	// The header's own checksum, after a change to it.
	void seal(uint64_t header)
	{
		uint8_t* h = at(header);
		put32(h + 16, 0);
		put32(h + 16, crc32({h, 92}));
	}
	uint64_t table_blocks() const { return (128 * 128 + block - 1) / block; }
	uint64_t first_usable() const { return 2 + table_blocks(); }
	uint64_t last_usable() const { return blocks - 2 - table_blocks(); }
	void protective()
	{
		uint8_t* b = at(0);
		std::memset(b, 0, block);
		b[446 + 4] = 0xEE;
		put32(b + 446 + 8, 1);
		put32(b + 446 + 12, uint32_t(blocks - 1));
		b[510] = 0x55;
		b[511] = 0xAA;
	}
	void gpt(const std::vector<Part>& parts)
	{
		protective();
		gpt_copy(parts, 1, 2);
		gpt_copy(parts, blocks - 1, blocks - 1 - table_blocks());
	}
	void mbr_entry(size_t i, uint8_t type, uint32_t first, uint32_t count, uint8_t status = 0)
	{
		uint8_t* b = at(0);
		b[510] = 0x55;
		b[511] = 0xAA;
		uint8_t* e = b + 446 + i * 16;
		e[0] = status;
		e[4] = type;
		put32(e + 8, first);
		put32(e + 12, count);
	}

	uint32_t block;
	uint64_t blocks;
	uint64_t bad = ~uint64_t{0}; // a block that cannot be read
	uint32_t reads = 0;
	std::vector<uint8_t> bytes;
};

} // namespace partition_fixture
