// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A superblock that passes every check, for the tests of KFS's format and for its fuzzer.
#pragma once

#include <cstring>
#include <kaos/kfs/key.hpp>
#include <kaos/kfs/node.hpp>

namespace kfs_fixture {

using namespace kaos::kfs;

inline constexpr u64 kBytes = 256 * kMiB;

inline Superblock make_super(unsigned slot = 0)
{
	Superblock sb{};
	sb.magic = kMagic;
	sb.version = kVersion;
	sb.size = kSuperSize;
	sb.block_shift = 12;
	sb.node_shift = 14;
	sb.group_shift = 15;
	sb.checksum = kSumXxh3;
	sb.copies = 2;
	sb.slot = u8(slot);
	sb.unicode = kaos::unicode::latest().version;
	sb.blocks = kBytes >> 12;
	for (unsigned i = 0; i < 16; i++) {
		sb.uuid[i] = u8(0xA0 + i);
	}
	sb.txn = 7;
	sb.mounts = 1;
	sb.time = 1'800'000'000'000'000'000;
	sb.secret = 0x0123456789ABCDEF;
	sb.free = 1000;
	std::strcpy(sb.name, "Test");
	super_sum(sb, sb.sum);
	return sb;
}

inline Volume make_volume()
{
	return {.sb = make_super(), .tables = &kaos::unicode::latest()};
}

// A pointer to a node at block `at`, written in transaction 5.
inline Pointer make_pointer(unsigned level, u64 at = 1024)
{
	Pointer p{};
	p.at[0] = at;
	p.at[1] = at + 20000;
	p.txn = 5;
	p.level = u8(level);
	return p;
}

} // namespace kfs_fixture
