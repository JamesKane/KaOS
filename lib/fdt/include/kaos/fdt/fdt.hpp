// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A bounded flattened-devicetree reader (LLD-01.6 §4.1, §4.2; Devicetree Specification v0.4,
// "Flattened Devicetree (DTB) Format"). Freestanding: no allocation, no node cache, every read
// checked against the blob, so it runs unchanged in the kernel, in host tests and in a fuzzer.
// Each query rescans from its starting node; a call visits at most struct_size / 4 tokens, so
// every call terminates on any input.
#pragma once

#include <cstdint>
#include <kstd/str_view.hpp>
#include <span>

namespace kaos::fdt {

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

inline constexpr u32 FDT_MAGIC = 0xd00dfeedu;
inline constexpr u32 FDT_BEGIN_NODE = 1;
inline constexpr u32 FDT_END_NODE = 2;
inline constexpr u32 FDT_PROP = 3;
inline constexpr u32 FDT_NOP = 4;
inline constexpr u32 FDT_END = 9;
inline constexpr u32 FDT_HEADER_SIZE = 40;
inline constexpr u32 FDT_MAX_SIZE = 2u << 20;
inline constexpr u32 FDT_MAX_DEPTH = 32;
inline constexpr u32 FDT_MAX_NAME = 256;

enum class Error : u8 {
	Ok,
	BadMagic,
	BadVersion,
	Truncated,
	BadOffset,
	BadToken,
	TooDeep,
	BadName,
	BadString,
	BadPropLen,
	NotFound,
};
const char* error_name(Error e);

// A property's value: a view into the blob, never copied.
struct Prop {
	const u8* data = nullptr;
	u32 len = 0;
};

class Blob
{
  public:
	// Validates the header (§4.2). On success `out` views `bytes`, which must outlive it.
	static Error open(std::span<const u8> bytes, Blob& out);
	// Every token of the struct block in bounds, nesting balanced and at most FDT_MAX_DEPTH,
	// every property name in the strings block, FDT_END after the root. After this succeeds,
	// queries fail only with NotFound.
	Error validate() const;

	// A node is the struct-block offset of its BEGIN_NODE token; 0 is the root.
	static constexpr u32 ROOT = 0;
	Error first_child(u32 node, u32& child) const;    // NotFound when none
	Error next_sibling(u32 node, u32& sibling) const; // NotFound after the last
	Error name(u32 node, kstd::StrView& out) const;   // "cpu@1"; "" for the root
	Error prop(u32 node, kstd::StrView name, Prop& out) const;
	// The #address-cells and #size-cells that apply to `node`'s reg: its parent's, defaults 2
	// and 1. The parent is found by a walk from the root.
	Error parent_cells(u32 node, u32& addr_cells, u32& size_cells) const;
	Error parent(u32 node, u32& out) const; // NotFound for the root
	// Own cells: the values `node` sets for its children.
	void own_cells(u32 node, u32& addr_cells, u32& size_cells) const;
	// "/", "/cpus", "/soc/serial@10000000"; a component without '@' also matches a node whose
	// name before '@' equals it.
	Error by_path(kstd::StrView path, u32& node) const;
	Error by_phandle(u32 phandle, u32& node) const; // linear scan; called rarely
	bool compatible(u32 node, std::span<const kstd::StrView> any_of) const;
	bool compatible(u32 node, kstd::StrView one) const;
	// Status okay: absent, "okay" or "ok".
	bool okay(u32 node) const;
	// A string property equal to `value` (the first string of the list).
	bool prop_is(u32 node, kstd::StrView name, kstd::StrView value) const;
	u32 phandle(u32 node) const; // 0 = none

	// Depth-first walk of the whole tree in document order. `fn(node, depth)` returns false
	// to skip the node's subtree. Returns BadToken / TooDeep / Truncated on a malformed block.
	template <typename Fn> Error walk(Fn&& fn) const;

	// The reservation block: (address, size) pairs, big-endian, up to the (0, 0) terminator.
	std::span<const u8> memreserve() const { return {base_ + rsv_off_, rsv_size_}; }
	u32 memreserve_count() const { return rsv_size_ / 16; }
	bool memreserve_entry(u32 i, u64& addr, u64& size) const;

	// Each property of `node`, in the order they stand, until `fn(name, name_offset, value)`
	// returns false. The offset is the name's in the strings block, which name_at() reads.
	template <typename Fn> Error each_prop(u32 node, Fn&& fn) const;
	Error name_at(u32 name_offset, kstd::StrView& out) const { return prop_name(name_offset, out); }

	u32 total_size() const { return size_; }
	u32 version() const { return version_; }
	const u8* data() const { return base_; }

	// Token-level access for walk(): the token at `off`, and the offset after it.
	struct Token {
		u32 kind;
		u32 off;       // this token's offset in the struct block
		u32 next;      // the following token's offset
		u32 name_off;  // BEGIN_NODE: name bytes; PROP: nameoff into strings
		u32 value_off; // PROP: value bytes (struct-block offset)
		u32 len;       // BEGIN_NODE: name length; PROP: value length
	};
	Error token(u32 off, Token& t) const;

  private:
	Error skip_subtree(u32 node, u32& after) const; // offset just past node's END_NODE
	Error prop_name(u32 nameoff, kstd::StrView& out) const;

	const u8* base_ = nullptr;
	u32 size_ = 0, version_ = 0;
	u32 struct_off_ = 0, struct_size_ = 0, strings_off_ = 0, strings_size_ = 0;
	u32 rsv_off_ = 0, rsv_size_ = 0;
};

// Big-endian reads.
inline u32 be32(const u8* p)
{
	return (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | u32(p[3]);
}
inline u64 be64(const u8* p)
{
	return (u64(be32(p)) << 32) | be32(p + 4);
}

// Cells `index .. index + count` of `p` (count 1 or 2) as one number; false when out of range.
bool cells(Prop p, u32 index, u32 count, u64& out);
// A u32 or u64 property (length 4 or 8).
bool read_u32(Prop p, u32& out);
bool read_u32_or_u64(Prop p, u64& out);
// String lists: NUL-terminated strings back to back.
bool string_list_contains(Prop p, kstd::StrView s);
// Linear iteration over a string list: start with off = 0; false at the end or on a missing
// terminator. (string_at rescans from the start; a loop over it is quadratic.)
bool next_string(Prop p, u32& off, kstd::StrView& out);
// The i-th string; false past the end or on a missing terminator.
bool string_at(Prop p, u32 i, kstd::StrView& out);
// The property as one string (its first), without the NUL; false if not terminated.
bool as_string(Prop p, kstd::StrView& out);

// ---- walk() ------------------------------------------------------------------------------

template <typename Fn> Error Blob::each_prop(u32 node, Fn&& fn) const
{
	Token t{};
	if (Error e = token(node, t); e != Error::Ok) {
		return e;
	}
	for (u32 off = t.next; token(off, t) == Error::Ok; off = t.next) {
		if (t.kind == FDT_NOP) {
			continue;
		}
		kstd::StrView name;
		if (t.kind != FDT_PROP) {
			return Error::Ok;
		}
		if (Error e = prop_name(t.name_off, name); e != Error::Ok) {
			return e;
		}
		if (!fn(name, t.name_off, Prop{.data = base_ + struct_off_ + t.value_off, .len = t.len})) {
			return Error::Ok;
		}
	}
	return Error::Truncated;
}

template <typename Fn> Error Blob::walk(Fn&& fn) const
{
	// skip_from[d] != 0: nodes at depth > d are skipped until depth returns to d.
	u32 depth = 0;
	u32 skip_depth = ~0u;
	u32 off = 0;
	const u32 limit = struct_size_ / 4 + 1;
	for (u32 n = 0; n < limit; ++n) {
		Token t{};
		if (Error e = token(off, t); e != Error::Ok) {
			return e;
		}
		switch (t.kind) {
		case FDT_BEGIN_NODE:
			if (depth >= FDT_MAX_DEPTH) {
				return Error::TooDeep;
			}
			if (skip_depth == ~0u && !fn(t.off, depth)) {
				skip_depth = depth;
			}
			++depth;
			break;
		case FDT_END_NODE:
			if (depth == 0) {
				return Error::BadToken;
			}
			--depth;
			if (depth == skip_depth) {
				skip_depth = ~0u;
			}
			if (depth == 0) {
				return Error::Ok;
			}
			break;
		case FDT_PROP:
		case FDT_NOP:
			break;
		default:
			return Error::BadToken;
		}
		off = t.next;
	}
	return Error::Truncated;
}

} // namespace kaos::fdt
