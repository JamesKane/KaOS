// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the engine's files share.
#pragma once

#include <cstring>
#include <kaos/kfs/engine.hpp>

namespace kaos::kfs {

// Who has every new node: the one user (HLD-10 §4.2).
inline constexpr u32 kUser = 1000;

inline Key K(const std::string& s)
{
	return {reinterpret_cast<const u8*>(s.data()), s.size()};
}
inline Key K(std::string_view s)
{
	return {reinterpret_cast<const u8*>(s.data()), s.size()};
}
inline std::string S(Key k)
{
	return {reinterpret_cast<const char*>(k.data()), k.size()};
}
template <class T> std::string raw(const T& v)
{
	return {reinterpret_cast<const char*>(&v), sizeof v};
}
template <class T> T as(const std::string& s, std::size_t at = 0)
{
	T v{};
	std::memcpy(&v, s.data() + at, sizeof v);
	return v;
}
inline bool starts(const std::string& s, Key prefix)
{
	return s.size() >= prefix.size() && std::memcmp(s.data(), prefix.data(), prefix.size()) == 0;
}
inline std::size_t cost(const Node& n, const Node::Entry& e)
{
	return item_size(e.key.size(), n.level != 0 ? sizeof(Pointer) : e.value.size()) + sizeof(Slot);
}

// The key of a number in an index: the value, then the node.
inline std::string number_key(i64 v, u64 ino)
{
	u8 key[16];
	encode_int(v, key);
	encode_uint(ino, key + 8);
	return {reinterpret_cast<const char*>(key), sizeof key};
}

inline Tree make_tree(u64 id, u32 type = 0, std::string name = {}, u64 cursor = 0,
                      u32 state = kRootReady)
{
	Tree t;
	t.id = id;
	t.type = type;
	t.name = std::move(name);
	t.cursor = cursor;
	t.state = state;
	return t;
}

// The entry of an inner node whose subtree has `key` (tree.cpp).
std::size_t child_index(const Node& n, Key key);

inline constexpr u64 kBlock = 4096;
inline constexpr u64 kFreeStep = 1024;   // extents that one step of a truncation or a burying frees
inline constexpr u64 kCloseBlocks = 256; // that one step of a commit copies: 1 to 2 ms
inline constexpr unsigned kWriteTries = 8; // times that a commit is written, if the medium fails
inline constexpr u64 kWornStep = 256;      // blocks: near a bad place there are more
inline constexpr u64 kReadBlocks = 64;     // of contents in one request
inline constexpr u64 kScrubBatch = 64;     // blocks of data in one step of the scrub
inline constexpr u64 kAttrChunksMax = u64{64} * 1024; // a longer attribute is in extents
inline constexpr u64 kAttrMax = u64{64} * kMiB;
inline constexpr u64 kAttrHead = 4096; // of a value, as far as an index can look
inline KeyBuf extents_of(u64 ino)
{
	return node_key(ino, kExtent);
}
// The extents of the attribute whose item has this key.
inline KeyBuf attr_extents(u64 ino, const std::string& key)
{
	return node_key(ino, kAttrExtent).bytes(K(key).subspan(9, 9));
}
inline KeyBuf at_block(KeyBuf stream, u64 block)
{
	return stream.be64(block);
}
inline constexpr u64 kTreeName = 16, kTreeSize = 17, kTreeModified = 18, kTreeCreated = 19;

} // namespace kaos::kfs
