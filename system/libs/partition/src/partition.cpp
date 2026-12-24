// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <cstring>
#include <kaos/partition/partition.hpp>
#include <vector>

namespace kaos::partition {

namespace {

[[maybe_unused]] constexpr uint32_t kTableBytes =
    128 * 128; // the most that a table may have: 32 blocks of 512

uint16_t le16(const uint8_t* p)
{
	return uint16_t(unsigned{p[0]} | unsigned{p[1]} << 8);
}
uint32_t le32(const uint8_t* p)
{
	return uint32_t{p[0]} | uint32_t{p[1]} << 8 | uint32_t{p[2]} << 16 | uint32_t{p[3]} << 24;
}
uint64_t le64(const uint8_t* p)
{
	return le32(p) | uint64_t{le32(p + 4)} << 32;
}

bool overlaps(const Table& t, uint64_t first, uint64_t count)
{
#if defined(KAOS_PARTITION_FLAW_OVERLAP)
	return t.count == kMax && first == count;
#endif
	for (uint32_t i = 0; i < t.count; i++) {
		const Entry& e = t.entries[i];
		if (first < e.first + e.count && e.first < first + count) {
			return true;
		}
	}
	return false;
}

// UTF-16LE to UTF-8; what is no character becomes U+FFFD.
void name_of(const uint8_t* units, uint32_t n, Entry& e)
{
	size_t at = 0;
	const auto put = [&](char32_t c) {
		if (c < 0x80) {
			e.name[at++] = char(c);
		} else if (c < 0x800) {
			e.name[at++] = char(0xC0 | c >> 6);
			e.name[at++] = char(0x80 | (c & 0x3F));
		} else if (c < 0x10000) {
			e.name[at++] = char(0xE0 | c >> 12);
			e.name[at++] = char(0x80 | (c >> 6 & 0x3F));
			e.name[at++] = char(0x80 | (c & 0x3F));
		} else {
			e.name[at++] = char(0xF0 | c >> 18);
			e.name[at++] = char(0x80 | (c >> 12 & 0x3F));
			e.name[at++] = char(0x80 | (c >> 6 & 0x3F));
			e.name[at++] = char(0x80 | (c & 0x3F));
		}
	};
	for (uint32_t i = 0; i < n; i++) {
		char32_t c = le16(units + size_t{i} * 2);
		if (c == 0) {
			break;
		}
		if (c >= 0xD800 && c < 0xDC00 && i + 1 < n) {
			const char32_t low = le16(units + size_t{i + 1} * 2);
			if (low >= 0xDC00 && low < 0xE000) {
				c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
				i++;
			} else {
				c = 0xFFFD;
			}
		} else if (c >= 0xD800 && c < 0xE000) {
			c = 0xFFFD;
		}
		put(c); // 36 units are 108 bytes at most
	}
	e.name_size = uint8_t(at);
}

struct Header {
	uint64_t first_usable = 0, last_usable = 0, table = 0;
	uint32_t entries = 0, entry_size = 0, table_crc = 0;
	uint8_t disk[16]{};
};

// The header in `b`, which was read from block `at`.
bool header(const uint8_t* b, uint32_t block, uint64_t blocks, uint64_t at, Header& h)
{
	const uint32_t size = le32(b + 12);
	if (std::memcmp(b, "EFI PART", 8) != 0 || le32(b + 8) != 0x00010000 || size < 92 ||
	    size > block || le64(b + 24) != at) {
		return false;
	}
	uint8_t copy[4096];
	std::memcpy(copy, b, size);
	std::memset(copy + 16, 0, 4);
	if (crc32({copy, size}) != le32(b + 16)) {
		return false;
	}
	h.first_usable = le64(b + 40);
	h.last_usable = le64(b + 48);
	std::memcpy(h.disk, b + 56, 16);
	h.table = le64(b + 72);
	h.entries = le32(b + 80);
	h.entry_size = le32(b + 84);
	h.table_crc = le32(b + 88);
#if defined(KAOS_PARTITION_FLAW_NO_BOUND)
	(void)blocks;
	return true;
#else
	const uint64_t bytes = uint64_t{h.entries} * h.entry_size;
	if (h.entry_size < 128 || h.entry_size > 512 || (h.entry_size & (h.entry_size - 1)) != 0 ||
	    h.entries == 0 || bytes > kTableBytes) {
		return false;
	}
	const uint64_t table_blocks = (bytes + block - 1) / block;
	return h.table >= 2 && h.table < blocks && table_blocks <= blocks - h.table &&
	       h.first_usable <= h.last_usable && h.last_usable < blocks && h.first_usable >= 2;
#endif
}

// One copy: its header at `at`. True: it is good, and `out` has its entries.
bool gpt(Reader& disk, uint32_t block, uint64_t blocks, uint64_t at, Table& out)
{
	std::vector<uint8_t> b(block);
	Header h;
	if (!disk.read(at, 1, b) || !header(b.data(), block, blocks, at, h)) {
		return false;
	}
	const uint64_t bytes = uint64_t{h.entries} * h.entry_size;
	const auto table_blocks = uint32_t((bytes + block - 1) / block);
	std::vector<uint8_t> table(size_t{table_blocks} * block);
	if (!disk.read(h.table, table_blocks, table) || crc32({table.data(), bytes}) != h.table_crc) {
		return false;
	}
	out.kind = Kind::Gpt;
	out.count = out.left_out = 0;
	std::memcpy(out.disk, h.disk, 16);
	for (uint32_t i = 0; i < h.entries; i++) {
		const uint8_t* e = table.data() + size_t{i} * h.entry_size;
		static constexpr uint8_t kNone[16]{};
		if (std::memcmp(e, kNone, 16) == 0) {
			continue;
		}
		const uint64_t first = le64(e + 32), last = le64(e + 40);
		// Inside what the header says is usable, and on nobody else's blocks.
		if (first > last || first < h.first_usable || last > h.last_usable ||
		    overlaps(out, first, last - first + 1) || out.count == kMax) {
			out.left_out++;
			continue;
		}
		Entry& to = out.entries[out.count++];
		to = {};
		to.number = i + 1;
		to.first = first;
		to.count = last - first + 1;
		to.flags = le64(e + 48);
		std::memcpy(to.type, e, 16);
		std::memcpy(to.unique, e + 16, 16);
		name_of(e + 56, 36, to);
	}
	return true;
}

enum class Mbr : uint8_t { None, Protective, Table };

Mbr mbr(const uint8_t* b, uint64_t blocks, Table& out)
{
	if (b[510] != 0x55 || b[511] != 0xAA) {
		return Mbr::None;
	}
	bool any = false, protective = false;
	for (size_t i = 0; i < 4; i++) {
		const uint8_t* e = b + 446 + i * 16;
		if ((e[0] & 0x7F) != 0) {
			return Mbr::None; // a boot sector of a file system has code here
		}
		any = any || e[4] != 0;
		protective = protective || e[4] == 0xEE;
	}
	if (!any) {
		return Mbr::None;
	}
	if (protective) {
		return Mbr::Protective;
	}
	out.kind = Kind::Mbr;
	out.count = out.left_out = 0;
	for (uint32_t i = 0; i < 4; i++) {
		const uint8_t* e = b + 446 + size_t{i} * 16;
		const uint8_t type = e[4];
		const uint64_t first = le32(e + 8), count = le32(e + 12);
		if (type == 0) {
			continue;
		}
		// No extended ones: their chains are another disk's worth of numbers to trust.
		if (type == 0x05 || type == 0x0F || type == 0x85 || first == 0 || count == 0 ||
		    first >= blocks || count > blocks - first || overlaps(out, first, count)) {
			out.left_out++;
			continue;
		}
		Entry& to = out.entries[out.count++];
		to = {};
		to.number = i + 1;
		to.mbr_type = type;
		to.first = first;
		to.count = count;
		to.flags = (e[0] & 0x80) != 0 ? 4 : 0; // as a GPT's "legacy BIOS bootable"
	}
	return Mbr::Table;
}

} // namespace

uint32_t crc32(std::span<const uint8_t> bytes)
{
	uint32_t c = ~uint32_t{0};
	for (const uint8_t b : bytes) {
		c ^= b;
		for (int i = 0; i < 8; i++) {
			c = c >> 1 ^ (0xEDB88320U & (0U - (c & 1U)));
		}
	}
	return ~c;
}

bool look(Reader& disk, uint32_t block, uint64_t blocks, Table& out)
{
	out = {};
	if (block < 512 || block > 4096 || (block & (block - 1)) != 0 || blocks == 0) {
		return false;
	}
	std::vector<uint8_t> zero(block);
	if (!disk.read(0, 1, zero)) {
		return false;
	}
	if (blocks > 2 * uint64_t{kTableBlocks}) {
		if (gpt(disk, block, blocks, 1, out)) {
			return true;
		}
		if (gpt(disk, block, blocks, blocks - 1, out)) {
			out.second = true;
			return true;
		}
	}
	out = {};
	switch (mbr(zero.data(), blocks, out)) {
	case Mbr::Table:
		return true;
	case Mbr::Protective:
		// A GPT was meant, and neither copy is good: its blocks are not one volume.
		out.kind = Kind::Gpt;
		out.damaged = true;
		return true;
	case Mbr::None:
		break;
	}
	out.kind = Kind::Whole;
	out.count = 1;
	out.entries[0] = {};
	out.entries[0].count = blocks;
	return true;
}

} // namespace kaos::partition
