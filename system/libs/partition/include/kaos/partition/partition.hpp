// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What is on a disk (LLD-06.2 §4.11): a GUID partition table, its second copy if the first is
// bad, else the four entries of a master boot record, else the whole disk as one volume. The disk
// is not trusted: every number is checked against the disk's size before it is used, and an entry
// that is wrong is left out.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace kaos::partition {

inline constexpr uint32_t kMax = 128;        // entries that are told
inline constexpr uint32_t kTableBlocks = 33; // read at each end of the disk, and block 0

enum class Kind : uint8_t { Whole, Mbr, Gpt };

struct Entry {
	uint32_t number = 0;  // 1 and up, its place in the table; 0: the whole disk
	uint8_t mbr_type = 0; // of a master boot record's entry
	uint8_t name_size = 0;
	uint64_t first = 0, count = 0; // blocks
	uint64_t flags = 0;            // a GPT entry's attributes
	uint8_t type[16]{}, unique[16]{};
	char name[112]{}; // UTF-8, of a GPT entry
};

struct Table {
	Kind kind = Kind::Whole;
	bool second = false;  // the first copy of the GPT was bad
	bool damaged = false; // a table was meant and none is good: nothing is told
	uint32_t count = 0;
	uint32_t left_out = 0; // entries that were wrong
	uint8_t disk[16]{};
	Entry entries[kMax];
};

class Reader
{
  public:
	// Whole blocks. False: the disk does not give them.
	virtual bool read(uint64_t first, uint32_t blocks, std::span<uint8_t> to) = 0;

  protected:
	~Reader() = default;
};

// `block` is 512 to 4,096 bytes. False: block 0 cannot be read, or the sizes are not a disk's.
bool look(Reader& disk, uint32_t block, uint64_t blocks, Table& out);

// The types that the vfs knows by name.
inline constexpr uint8_t kTypeEfi[16] = {0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11,
                                         0xba, 0x4b, 0x00, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b};
inline constexpr uint8_t kTypeBasicData[16] = {0xa2, 0xa0, 0xd0, 0xeb, 0xe5, 0xb9, 0x33, 0x44,
                                               0x87, 0xc0, 0x68, 0xb6, 0xb7, 0x26, 0x99, 0xc7};
// KaOS's own: 4b614f53-4b46-5331-8000-766f6c756d65.
inline constexpr uint8_t kTypeKfs[16] = {0x53, 0x4f, 0x61, 0x4b, 0x46, 0x4b, 0x31, 0x53,
                                         0x80, 0x00, 0x76, 0x6f, 0x6c, 0x75, 0x6d, 0x65};

uint32_t crc32(std::span<const uint8_t> bytes);

} // namespace kaos::partition
