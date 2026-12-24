// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A tree node as bytes (LLD-06.3 §3.4, §4.1, §5): the checks before anything of a volume is
// believed, a view over checked bytes, and an editor that keeps the one form a node has.
// Functions over bytes: no allocation, no system calls.
#pragma once

#include <kaos/kfs/format.hpp>
#include <kaos/unicode/unicode.hpp>

namespace kaos::kfs {

using Key = std::span<const u8>;
using Bytes = std::span<const u8>;

// memcmp, the shorter first.
constexpr int compare(Key a, Key b)
{
	const std::size_t n = a.size() < b.size() ? a.size() : b.size();
	for (std::size_t i = 0; i < n; i++) {
		if (a[i] != b[i]) {
			return a[i] < b[i] ? -1 : 1;
		}
	}
	return a.size() == b.size() ? 0 : a.size() < b.size() ? -1 : 1;
}

enum class Damage : u8 {
	None,
	Magic,
	Version,
	Feature,
	Range,
	Reserved,
	Sum,
	Level,
	Order,
	Overlap,
	Name,
	Item
};
const char* damage_name(Damage d);

// What the checks need to know of the volume.
struct Volume {
	Superblock sb;
	const unicode::Tables* tables; // nullptr: names' hashes cannot be checked (read-only)
};

// BLAKE3-256 of the first 4,064 bytes, whatever the volume's checksum is.
void super_sum(const Superblock& sb, u8 out[kSumSize]);
// A block's or a node's checksum, by the volume's algorithm: 8 or 32 bytes, the rest 0.
void sum_of(u8 algorithm, Bytes data, u8 out[kSumSize]);

// `there`: the size of the partition in blocks of 4 KiB... of the superblock's own block size
// once that is known: the caller gives bytes.
Damage check_superblock(std::span<const u8, kSuperSize> bytes, u64 bytes_there, unsigned slot,
                        Superblock& out);
// Blocks [at, at + count) are in the volume and touch no superblock slot.
bool usable(const Superblock& sb, u64 at, u64 count);
Damage check_pointer(const Pointer& p, unsigned level, const Superblock& sb);

class NodeView
{
  public:
	NodeView() = default;
	explicit NodeView(Bytes node) : node_(node) {}

	const NodeHeader& header() const { return *reinterpret_cast<const NodeHeader*>(node_.data()); }
	unsigned count() const { return header().count; }
	unsigned level() const { return header().level; }
	Slot slot(unsigned i) const
	{
		Slot s{};
		__builtin_memcpy(&s, node_.data() + sizeof(NodeHeader) + sizeof(Slot) * i, sizeof s);
		return s;
	}
	Key key(unsigned i) const
	{
		const Slot s = slot(i);
		return node_.subspan(s.offset, s.key);
	}
	Bytes value(unsigned i) const
	{
		const Slot s = slot(i);
		return node_.subspan(s.offset + pad8(s.key), s.value);
	}
	Pointer child(unsigned i) const
	{
		Pointer p{};
		__builtin_memcpy(&p, value(i).data(), sizeof p);
		return p;
	}
	// The first slot whose key is not less than `key`; count() if there is none.
	unsigned lower(Key key) const;
	// In an inner node: the child that has `key`: the last slot whose key is not greater.
	unsigned child_for(Key key) const;
	bool find(Key key, unsigned& at) const
	{
		at = lower(key);
		return at < count() && compare(this->key(at), key) == 0;
	}
	std::size_t free() const { return header().high - header().low; }
	Bytes bytes() const { return node_; }

  private:
	Bytes node_;
};

// All of §4.1's checks of a node but its checksum: the caller compares sum_of() with the pointer,
// and tries the other copy. Keys must be in [low, high); an empty `high` is no bound.
Damage check_node(Bytes node, const Pointer& p, const Volume& v, u64 tree, Key low, Key high);
// One item of a leaf of `tree`.
Damage check_item(const Volume& v, u64 tree, Key key, Bytes value);

// A node that is being changed. Items stand packed from the end in the order of the slots, so
// the same contents are the same bytes.
class NodeEditor
{
  public:
	explicit NodeEditor(std::span<u8> node) : node_(node) {}

	static void format(std::span<u8> node, unsigned level, u64 tree);
	NodeView view() const { return NodeView(node_); }
	bool fits(std::size_t key, std::size_t value) const
	{
		return view().free() >= item_size(key, value) + sizeof(Slot);
	}
	// At slot i, which must be where the key belongs. False: no room, nothing changed.
	bool insert(unsigned i, Key key, Bytes value);
	bool replace(unsigned i, Bytes value);
	void erase(unsigned i);
	// Slots [from, count) move to `right`, which is formatted for it.
	void split(std::span<u8> right, unsigned from);
	// All of `right` behind this node's slots. False: no room, nothing changed.
	bool join(Bytes right);
	// Before it is written: the fields that say where and when.
	void seal(u64 txn, u64 at, const u8 uuid[16]);

  private:
	NodeHeader& header() { return *reinterpret_cast<NodeHeader*>(node_.data()); }
	void put_slot(unsigned i, const Slot& s)
	{
		__builtin_memcpy(node_.data() + sizeof(NodeHeader) + sizeof(Slot) * i, &s, sizeof s);
	}
	std::size_t end_of(unsigned i) const; // where the items of slots >= i end
	std::span<u8> node_;
};

// A name of an entry: UTF-8, 1 to 255 bytes, no '/', no NUL, not "." or "..".
bool name_ok(Bytes name);
// §3.6: XXH3-64 of the NFC form, seeded with the volume's secret.
u64 name_hash(const unicode::Tables& t, u64 secret, Bytes name);
// An attribute's name is compared byte by byte: the hash of its bytes.
inline u64 attr_hash(u64 secret, Bytes name)
{
	return xxh3_64(name, secret);
}

} // namespace kaos::kfs
