// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Keys (LLD-06.3 §3.5, §3.6, §3.8): how each tree spells them, and the encoding of an
// attribute's value in an index.
#pragma once

#include <kaos/kfs/node.hpp>

namespace kaos::kfs {

// A key that is put together, at most kKeyMax bytes.
class KeyBuf
{
  public:
	KeyBuf& u8v(u8 v)
	{
		b_[n_++] = v;
		return *this;
	}
	KeyBuf& be32(u32 v)
	{
		for (unsigned i = 4; i-- > 0;) {
			b_[n_++] = u8(v >> (8 * i));
		}
		return *this;
	}
	KeyBuf& be64(u64 v)
	{
		for (unsigned i = 8; i-- > 0;) {
			b_[n_++] = u8(v >> (8 * i));
		}
		return *this;
	}
	KeyBuf& bytes(Bytes s)
	{
		for (const u8 c : s) {
			b_[n_++] = c;
		}
		return *this;
	}
	Key key() const { return {b_, n_}; }
	operator Key() const { return key(); }
	std::size_t size() const { return n_; }
	u8* data() { return b_; }
	void resize(std::size_t n) { n_ = n; }

  private:
	u8 b_[kKeyMax + 8]{};
	std::size_t n_ = 0;
};

constexpr u64 be64_at(Key k, std::size_t at)
{
	u64 v = 0;
	for (std::size_t i = 0; i < 8; i++) {
		v = (v << 8) | k[at + i];
	}
	return v;
}
constexpr u32 be32_at(Key k, std::size_t at)
{
	u32 v = 0;
	for (std::size_t i = 0; i < 4; i++) {
		v = (v << 8) | k[at + i];
	}
	return v;
}

// The Nodes tree: ino, kind, then what the kind has.
inline KeyBuf node_key(u64 ino, u8 kind)
{
	return KeyBuf().be64(ino).u8v(kind);
}
inline KeyBuf node_key(u64 ino, u8 kind, u64 a)
{
	return KeyBuf().be64(ino).u8v(kind).be64(a);
}
inline KeyBuf node_key(u64 ino, u8 kind, u64 a, u64 b)
{
	return KeyBuf().be64(ino).u8v(kind).be64(a).be64(b);
}
inline KeyBuf hashed_key(u64 ino, u8 kind, u64 hash, u8 n)
{
	return KeyBuf().be64(ino).u8v(kind).be64(hash).u8v(n);
}
inline KeyBuf root_key(u64 tree)
{
	return KeyBuf().be64(tree);
}
inline KeyBuf index_info_key(u64 tree)
{
	return KeyBuf().be64(tree).u8v(1);
}
inline KeyBuf group_key(u32 group)
{
	return KeyBuf().u8v(0).be32(group);
}
inline KeyBuf free_key(u64 at)
{
	return KeyBuf().u8v(1).be64(at);
}

// The types that an index knows (the Support Kit's codes).
enum : u32 {
	kTypeInt8 = 0x42595445,   // 'BYTE'
	kTypeInt16 = 0x53485254,  // 'SHRT'
	kTypeInt32 = 0x4C4F4E47,  // 'LONG'
	kTypeInt64 = 0x4C4C4E47,  // 'LLNG'
	kTypeUInt8 = 0x55425954,  // 'UBYT'
	kTypeUInt16 = 0x55534854, // 'USHT'
	kTypeUInt32 = 0x554C4E47, // 'ULNG'
	kTypeUInt64 = 0x554C4C47, // 'ULLG'
	kTypeFloat = 0x464C4F54,  // 'FLOT'
	kTypeDouble = 0x44424C45, // 'DBLE'
	kTypeBool = 0x424F4F4C,   // 'BOOL'
	kTypeTime = 0x54494D45,   // 'TIME'
	kTypeOff = 0x4F464654,    // 'OFFT'
	kTypeSize = 0x53495A54,   // 'SIZT'
	kTypeSSize = 0x53535A54,  // 'SSZT'
	kTypeString = 0x43535452, // 'CSTR'
	kTypeMime = 0x4D494D53,   // 'MIMS'
};
enum class KeyClass : u8 { None, Int, UInt, Double, String };
KeyClass key_class(u32 type);

// The parts of an index key before the ino.
std::size_t encode_int(i64 v, u8* out);       // 8
std::size_t encode_uint(u64 v, u8* out);      // 8
std::size_t encode_double(double v, u8* out); // 8; 0 for a NaN
// Folded, NFC, cut to 255 bytes at a code point's end, then a byte 0. 0: not valid UTF-8.
std::size_t encode_string(const unicode::Tables& t, Bytes text, u8* out);
// The same without the byte 0: what a key begins with if its string begins with `text`.
std::size_t encode_prefix(const unicode::Tables& t, Bytes text, u8* out);

// §3.8: the whole key of `value` of an attribute of `type` on node `ino`. 0: it is not in the
// index (a size that does not fit the type, a NaN, a type without keys).
std::size_t encode_index_key(u32 type, Bytes value, u64 ino, const unicode::Tables& t,
                             u8 (&out)[kKeyMax]);

} // namespace kaos::kfs
