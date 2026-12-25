// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// KFS on disk (LLD-06.3 §2, §3): every byte, with an assertion for each size and offset.
// Numbers are little-endian; keys are byte strings in which numbers stand big-endian, so that
// comparing bytes puts them in order. Reserved bytes are 0.
#pragma once

#include <bit>
#include <cstddef>
#include <kaos/kfs/xxh3.hpp>

namespace kaos::kfs {

static_assert(std::endian::native == std::endian::little);

inline constexpr u64 kMagic = 0x3153464B534F614B; // "KaOSKFS1"
inline constexpr u32 kNodeMagic = 0x4E53464B;     // "KFSN"
inline constexpr u32 kVersion = 1;
inline constexpr std::size_t kSuperSize = 4096;
inline constexpr u64 kSlotBytes = u64{64} * 1024; // each superblock slot; 4 KiB of it are used
inline constexpr u64 kMiB = u64{1024} * 1024;
inline constexpr u64 kVolumeMin = 64 * kMiB;
inline constexpr u64 kBlocksMax = u64{1} << 48;
inline constexpr std::size_t kKeyMax = 264;
inline constexpr unsigned kLevels = 8;
inline constexpr std::size_t kNameMax = 255;
inline constexpr std::size_t kSumSize = 32;
inline constexpr u64 kChunkedAttr = u64{64} * 1024; // larger attributes have extents

enum : u8 { kSumXxh3 = 1, kSumBlake3 = 2 };
inline constexpr u16 kSuperClean = 1, kSuperSystem = 2;

// §3.3.
struct Pointer {
	u64 at[2];
	u64 txn;
	u8 level;
	u8 zero[7];
	u8 sum[kSumSize];

	bool null() const { return at[0] == 0; }
};
static_assert(sizeof(Pointer) == 64 && offsetof(Pointer, txn) == 16);
static_assert(offsetof(Pointer, level) == 24 && offsetof(Pointer, sum) == 32);

struct Run {
	u64 at, blocks;
};

// §3.2.
struct Superblock {
	u64 magic;
	u32 version;
	u32 size;
	u64 need, need_write, optional;
	u8 block_shift, node_shift, group_shift, checksum, copies, slot;
	u16 flags;
	u32 unicode;
	u32 zero0;
	u64 blocks;
	u8 uuid[16];
	u64 txn;
	u64 mounts;
	i64 time;
	u64 secret;
	Pointer root;
	u64 free;
	u64 nodes;
	Run spare;
	char name[256];
	u8 zero1[3600];
	u8 sum[kSumSize];

	u64 block_size() const { return u64{1} << block_shift; }
	u64 node_size() const { return u64{1} << node_shift; }
	u64 node_blocks() const { return u64{1} << unsigned(node_shift - block_shift); }
	std::size_t sum_size() const { return checksum == kSumBlake3 ? 32 : 8; }
};
static_assert(sizeof(Superblock) == kSuperSize);
static_assert(offsetof(Superblock, need) == 16 && offsetof(Superblock, block_shift) == 40);
static_assert(offsetof(Superblock, flags) == 46 && offsetof(Superblock, unicode) == 48);
static_assert(offsetof(Superblock, blocks) == 56 && offsetof(Superblock, uuid) == 64);
static_assert(offsetof(Superblock, txn) == 80 && offsetof(Superblock, mounts) == 88);
static_assert(offsetof(Superblock, time) == 96 && offsetof(Superblock, secret) == 104);
static_assert(offsetof(Superblock, root) == 112 && offsetof(Superblock, free) == 176);
static_assert(offsetof(Superblock, nodes) == 184 && offsetof(Superblock, spare) == 192);
static_assert(offsetof(Superblock, name) == 208 && offsetof(Superblock, zero1) == 464);
static_assert(offsetof(Superblock, sum) == 4064);

// §3.1: where slot n of a volume of `bytes` begins. Pair A is slots 0 and 2, pair B 1 and 3.
constexpr u64 slot_place(u64 bytes, unsigned slot)
{
	const u64 l = bytes / kSlotBytes * kSlotBytes;
	return slot == 0 ? 0 : slot == 1 ? kMiB : slot == 2 ? l - kMiB : l - kSlotBytes;
}
constexpr unsigned pair_of(u64 txn)
{
	return unsigned(txn & 1); // even: A, odd: B
}

// §3.4.
struct NodeHeader {
	u32 magic;
	u8 level;
	u8 zero0;
	u16 count;
	u64 tree;
	u64 txn;
	u64 at;
	u8 uuid[16];
	u32 low;  // end of the slots
	u32 high; // start of the items
	u64 zero1;
};
static_assert(sizeof(NodeHeader) == 64 && offsetof(NodeHeader, count) == 6);
static_assert(offsetof(NodeHeader, tree) == 8 && offsetof(NodeHeader, uuid) == 32);
static_assert(offsetof(NodeHeader, low) == 48 && offsetof(NodeHeader, high) == 52);

struct Slot {
	u32 offset; // of the key, a multiple of 8; the value begins at the next multiple of 8 after it
	u16 key;    // bytes
	u16 zero;
	u32 value; // bytes
};
static_assert(sizeof(Slot) == 12);

constexpr std::size_t pad8(std::size_t n)
{
	return (n + 7) & ~std::size_t{7};
}
// What an item takes in a node, without its slot.
constexpr std::size_t item_size(std::size_t key, std::size_t value)
{
	return pad8(key) + pad8(value);
}
// §2 kItemMax: key, value and slot of the largest item; a node holds four of them.
constexpr std::size_t item_max(std::size_t node_size)
{
	return (node_size - sizeof(NodeHeader)) / 4;
}
constexpr std::size_t inline_file_max(std::size_t node_size)
{
	const std::size_t n = node_size / 4 - 128;
	return n < 3072 ? n : 3072;
}
constexpr std::size_t inline_attr_max(std::size_t node_size)
{
	const std::size_t n = node_size / 4 - 384;
	return n < 1024 ? n : 1024;
}

// §3.5: the trees.
enum : u64 {
	kTreeRoot = 1,
	kTreeNodes = 2,
	kTreeSpace = 3,
	kTreeOrphans = 4,
	kTreeSnapshots = 5, // kept
	kTreeDead = 6,      // kept
	kTreeFirstIndex = 16,
};
enum : u32 { kRootReady = 0, kRootBuilding = 1, kRootRemoving = 2 };

struct Root {
	Pointer pointer;
	u64 items;
	u32 state;
	u32 zero0;
	u64 cursor; // where the building is; for the Nodes tree the next ino
	u64 scrub;  // of the Nodes tree: the scrub (below); else 0
};
// LLD-06.4 §4.11: the two highest bits say what the others are. 0: no pass is under way, and the
// time of the last one's end, in seconds since 1970 (0: there was none). kScrubNodes: the pass is
// at this ino in the Nodes tree. kScrubOthers: that tree is done, the others are not.
inline constexpr u64 kScrubNodes = u64{1} << 62, kScrubOthers = u64{2} << 62,
                     kScrubWhat = u64{3} << 62;
static_assert(sizeof(Root) == 96 && offsetof(Root, items) == 64 && offsetof(Root, cursor) == 80);

struct IndexInfo { // the value of (tree, 1) in the Root tree; the name follows
	u32 type;
	u32 zero;
};
struct GroupSummary { // Space: (0, group)
	u64 free;
	u64 longest; // or a lower bound of it
};

// §3.6: kinds of items of a node.
enum : u8 {
	kNode = 0,
	kInline = 1,
	kParent = 2,
	kName = 3,
	kSequence = 4,
	kExtent = 5,
	kAttr = 6,
	kAttrChunk = 7,
	kAttrExtent = 8,
};
inline constexpr u64 kRootIno = 1;

// §3.7.
enum : u32 {
	kInodeInline = 1 << 0,
	kInodeAttrs = 1 << 1,
	kInodePreallocated = 1 << 2, // it may have extents that are not written, also behind its end
	kInodeCut = 1 << 3,          // it was cut shorter; extents behind its end are still to go
};
struct Inode {
	u32 mode;
	u32 uid, gid;
	u32 links;
	u64 size;      // bytes; a directory: entries
	u64 allocated; // blocks
	i64 created, modified, changed, accessed;
	u64 data_version;
	u64 txn;
	u64 next_sequence;
	u32 flags;
	u32 extents;
	u32 reads;
	u32 read_day;
	u32 group; // where its contents begin to look for room
	u8 zero[20];
};
static_assert(sizeof(Inode) == 128 && offsetof(Inode, links) == 12 && offsetof(Inode, size) == 16);
static_assert(offsetof(Inode, created) == 32 && offsetof(Inode, data_version) == 64);
static_assert(offsetof(Inode, next_sequence) == 80 && offsetof(Inode, flags) == 88);
static_assert(offsetof(Inode, reads) == 96 && offsetof(Inode, group) == 104);

enum : u32 { kExtentUnwritten = 1 << 0 };
struct Extent { // one checksum for each block follows, unless it is unwritten
	u64 at;
	u64 txn;
	u32 blocks;
	u32 flags;
};
static_assert(sizeof(Extent) == 24);

struct NameValue { // kName; the name follows
	u64 ino;
	u64 sequence;
	u8 type; // DT_*
};
inline constexpr std::size_t kNameValueSize = 17;
inline constexpr std::size_t kSequenceValueSize = 9; // ino, type; the name follows

enum : u8 { kAttrHere = 0, kAttrChunks = 1, kAttrExtents = 2 };
struct AttrValue { // the name follows, then the value if it is here
	u32 type;
	u8 name_length;
	u8 where;
	u16 zero;
	u64 size;
};
static_assert(sizeof(AttrValue) == 16);

// The file types of a mode, as in <sys/stat.h>, and of a directory entry.
inline constexpr u32 kModeType = 0170000, kModeFile = 0100000, kModeDir = 0040000;
inline constexpr u32 kModeLink = 0120000;
enum : u8 { kDtDir = 4, kDtFile = 8, kDtLink = 10 };

// §3.9.
inline constexpr u64 kNeedSnapshots = 1 << 0;
inline constexpr u64 kNeedKnown = 0, kNeedWriteKnown = 0;

} // namespace kaos::kfs
