// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The bytes of a flat message (LLD-04.1 §3) and the check that a reader makes before it trusts any
// of them (§4.1). A message has exactly one flat form, so the check compares each offset with a
// running sum. It is a template over who judges: production stops at the first rule that is broken,
// the tests see which it was, and can go past it.
#pragma once

#include <TypeConstants.h>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace BPrivate {

static_assert(std::endian::native == std::endian::little);

inline constexpr uint32_t kFlatMagic = 0x4B4D5347; // 'KMSG'
inline constexpr uint16_t kFlatVersion = 1;
inline constexpr uint32_t kMaxFlatSize = 64u << 20;
inline constexpr uint32_t kMaxFields = 65'535;
inline constexpr uint32_t kMaxName = 255; // B_FIELD_NAME_LENGTH
inline constexpr uint32_t kMaxCaps = 8'192;
inline constexpr uint32_t kNoCap = 0xFFFF'FFFF;

struct FlatHeader {
	uint32_t magic;
	uint16_t version;
	uint16_t header_size;
	uint32_t total_size;
	uint32_t flags;
	uint32_t what;
	uint32_t field_count;
	uint32_t fields_off;
	uint32_t names_off;
	uint32_t data_off;
	uint32_t data_size;
	uint16_t cap_count;
	uint16_t specifier;
	uint32_t reply_id;
	uint32_t route;
	uint32_t reserved0;
	uint16_t cap_base;
	uint16_t reply_cap;
	uint32_t reserved1;
};
static_assert(sizeof(FlatHeader) == 64 && offsetof(FlatHeader, cap_base) == 56);

inline constexpr uint32_t kReplyWanted = 1u << 0;
inline constexpr uint32_t kIsReply = 1u << 1;
inline constexpr uint32_t kWasDropped = 1u << 3;
inline constexpr uint32_t kFlatFlags = kReplyWanted | kIsReply | kWasDropped;

struct FlatField {
	uint32_t type;
	uint32_t flags;
	uint32_t name_off;
	uint32_t name_len;
	uint32_t count;
	uint32_t data_off;
	uint32_t data_size;
	uint32_t name_hash;
};
static_assert(sizeof(FlatField) == 32);

inline constexpr uint32_t kFixedSize = 1u << 0;
inline constexpr uint32_t kCapability = 1u << 1;

// Where an item of variable size is.
struct FlatPair {
	uint32_t offset;
	uint32_t size;
};

struct FlatNodeRef {
	uint32_t cap;
	int32_t device;
	int64_t node;
};
struct FlatRef { // the name and its NUL follow
	uint32_t cap;
	int32_t device;
	int64_t directory;
};
static_assert(sizeof(FlatNodeRef) == 16 && sizeof(FlatRef) == 16);

constexpr uint64_t round8(uint64_t n)
{
	return (n + 7) & ~uint64_t{7};
}

// FNV-1a.
constexpr uint32_t name_hash(const char* name, std::size_t length)
{
	uint32_t h = 0x811C'9DC5;
	for (std::size_t i = 0; i < length; i++) {
		h = (h ^ uint8_t(name[i])) * 0x0100'0193;
	}
	return h;
}

// What §2.1 says of a type.
struct TypeRule {
	enum Kind : uint8_t { own, fixed, variable, never } kind;
	uint8_t size;    // of a fixed item
	bool capability; // items begin with the index of one
};

constexpr TypeRule type_rule(uint32_t type)
{
	switch (type) {
	case B_BOOL_TYPE:
	case B_INT8_TYPE:
	case B_UINT8_TYPE:
	case B_CHAR_TYPE:
		return {TypeRule::fixed, 1, false};
	case B_INT16_TYPE:
	case B_UINT16_TYPE:
		return {TypeRule::fixed, 2, false};
	case B_INT32_TYPE:
	case B_UINT32_TYPE:
	case B_FLOAT_TYPE:
	case B_RGB_COLOR_TYPE:
		return {TypeRule::fixed, 4, false};
	case B_INT64_TYPE:
	case B_UINT64_TYPE:
	case B_DOUBLE_TYPE:
	case B_OFF_T_TYPE:
	case B_SIZE_T_TYPE:
	case B_SSIZE_T_TYPE:
	case B_TIME_TYPE:
	case B_POINT_TYPE:
	case B_SIZE_TYPE:
	case B_ALIGNMENT_TYPE:
		return {TypeRule::fixed, 8, false};
	case B_RECT_TYPE:
		return {TypeRule::fixed, 16, false};
	case B_MESSENGER_TYPE:
	case B_HANDLE_TYPE:
		return {TypeRule::fixed, 4, true};
	case B_NODE_REF_TYPE:
		return {TypeRule::fixed, 16, true};
	case B_REF_TYPE:
		return {TypeRule::variable, 0, true};
	case B_STRING_TYPE:
	case B_MESSAGE_TYPE:
		return {TypeRule::variable, 0, false};
	case B_POINTER_TYPE:
	case B_OBJECT_TYPE:
	case B_ANY_TYPE:
	case 0:
		return {TypeRule::never, 0, false};
	default:
		return {TypeRule::own, 0, false};
	}
}

// The lines of §4.1, each once.
enum class Rule : uint8_t {
	size,
	magic,
	version,
	header_size,
	total_size,
	flags,
	reserved,
	field_count,
	fields_off,
	names_off,
	name_off,
	name_len,
	name_inside,
	name_nul,
	name_end,
	name_hash,
	data_off,
	data_inside,
	count,
	type,
	type_flags,
	fixed_size,
	pairs_inside,
	item_off,
	item_inside,
	item_padding,
	items_end,
	boolean,
	string_nul,
	string_end,
	capability,
	nested_header,
	nested_size,
	nested_delivery,
	nested_caps,
	field_padding,
	names_end,
	names_padding,
	data_end,
	reply_cap,
	cap_count,
	cap_base,
	unique,
	kCount,
};

inline bool all_zero(const std::byte* at, std::size_t n)
{
	for (std::size_t i = 0; i < n; i++) {
		if (at[i] != std::byte{0}) {
			return false;
		}
	}
	return true;
}

// `ok(rule, holds)` says whether to go on. `bytes` is 8-aligned and nobody else changes it.
// `cap_base` is what a message inside another must say; that one's own check has read it already.
// The names' being different is left to the caller, who sorts them for his index anyway.
template <class Ok>
bool check_flat(std::span<const std::byte> bytes, uint32_t caps, uint32_t cap_base, Ok&& ok)
{
	const uint64_t size = bytes.size();
	const std::byte* const base = bytes.data();
	if (!ok(Rule::size, size >= sizeof(FlatHeader) && size % 8 == 0 && size <= kMaxFlatSize)) {
		return false;
	}
	const auto& h = *reinterpret_cast<const FlatHeader*>(base);
	const uint64_t names_off = sizeof(FlatHeader) + uint64_t{h.field_count} * sizeof(FlatField);
	if (!ok(Rule::magic, h.magic == kFlatMagic) || !ok(Rule::version, h.version == kFlatVersion) ||
	    !ok(Rule::header_size, h.header_size == sizeof(FlatHeader)) ||
	    !ok(Rule::total_size, h.total_size == size) ||
	    !ok(Rule::flags, (h.flags & ~kFlatFlags) == 0) ||
	    !ok(Rule::reserved, h.reserved0 == 0 && h.reserved1 == 0) ||
	    !ok(Rule::field_count, h.field_count <= kMaxFields) ||
	    !ok(Rule::fields_off, h.fields_off == sizeof(FlatHeader)) ||
	    !ok(Rule::names_off, h.names_off == names_off && names_off <= size) ||
	    !ok(Rule::cap_base, h.cap_base == cap_base)) {
		return false;
	}
	// The names end where the items begin, and both are inside.
	if (!ok(Rule::names_end,
	        h.data_off >= names_off && h.data_off <= size && h.data_off % 8 == 0)) {
		return false;
	}
	const auto* const fields = reinterpret_cast<const FlatField*>(base + sizeof(FlatHeader));
	uint64_t name = names_off;
	uint64_t data = h.data_off;
	uint64_t cap = 0;
	const auto takes = [&](uint32_t index) {
		if (index == kNoCap) {
			return true;
		}
		return index == cap++;
	};
	for (uint32_t i = 0; i < h.field_count; i++) {
		const FlatField& f = fields[i];
		if (!ok(Rule::name_off, f.name_off == name) ||
		    !ok(Rule::name_len, f.name_len <= kMaxName) ||
		    !ok(Rule::name_inside, name + f.name_len + 1 <= h.data_off)) {
			return false;
		}
		const auto* const text = reinterpret_cast<const char*>(base + name);
		if (!ok(Rule::name_nul, std::memchr(text, 0, f.name_len) == nullptr) ||
		    !ok(Rule::name_end, text[f.name_len] == 0) ||
		    !ok(Rule::name_hash, f.name_hash == name_hash(text, f.name_len))) {
			return false;
		}
		name += f.name_len + 1;

		const uint64_t end = data + f.data_size;
		const TypeRule rule = type_rule(f.type);
		const bool fixed = (f.flags & kFixedSize) != 0;
		if (!ok(Rule::data_off, f.data_off == data) || !ok(Rule::data_inside, end <= size) ||
		    !ok(Rule::count, f.count >= 1) || !ok(Rule::type, rule.kind != TypeRule::never) ||
		    !ok(Rule::type_flags,
		        (f.flags & ~(kFixedSize | kCapability)) == 0 &&
		            ((f.flags & kCapability) != 0) == rule.capability &&
		            (rule.kind == TypeRule::own || fixed == (rule.kind == TypeRule::fixed)))) {
			return false;
		}
		if (fixed) {
			if (!ok(Rule::fixed_size, rule.kind == TypeRule::fixed
			                              ? uint64_t{f.count} * rule.size == f.data_size
										  : f.data_size != 0 && f.data_size % f.count == 0)) {
				return false;
			}
			for (uint32_t n = 0; f.type == B_BOOL_TYPE && n < f.count; n++) {
				if (!ok(Rule::boolean, base[data + n] <= std::byte{1})) {
					return false;
				}
			}
			for (uint32_t n = 0; rule.capability && n < f.count; n++) {
				const auto* const at =
				    reinterpret_cast<const uint32_t*>(base + data + uint64_t{n} * rule.size);
				if (!ok(Rule::capability, takes(*at))) {
					return false;
				}
			}
		} else {
			uint64_t at = data + uint64_t{f.count} * sizeof(FlatPair);
			if (!ok(Rule::pairs_inside, at <= end)) {
				return false;
			}
			const auto* const pairs = reinterpret_cast<const FlatPair*>(base + data);
			for (uint32_t n = 0; n < f.count; n++) {
				const uint64_t length = pairs[n].size;
				const uint64_t next = round8(at + length);
				if (!ok(Rule::item_off, pairs[n].offset == at) ||
				    !ok(Rule::item_inside, next <= end) ||
				    !ok(Rule::item_padding, all_zero(base + at + length, next - at - length))) {
					return false;
				}
				const std::byte* const item = base + at;
				uint64_t head = 0; // before a string
				if (f.type == B_REF_TYPE) {
					head = sizeof(FlatRef);
					if (!ok(Rule::string_end, length > head) ||
					    !ok(Rule::capability, takes(*reinterpret_cast<const uint32_t*>(item)))) {
						return false;
					}
				}
				if (f.type == B_REF_TYPE || f.type == B_STRING_TYPE) {
					if (!ok(Rule::string_end, length > head && item[length - 1] == std::byte{0}) ||
					    !ok(Rule::string_nul,
					        std::memchr(item + head, 0, length - head - 1) == nullptr)) {
						return false;
					}
				}
				if (f.type == B_MESSAGE_TYPE) {
					if (!ok(Rule::nested_size, length >= sizeof(FlatHeader))) {
						return false;
					}
					const auto& in = *reinterpret_cast<const FlatHeader*>(item);
					if (!ok(Rule::nested_header, in.magic == kFlatMagic &&
					                                 in.version == kFlatVersion &&
					                                 in.header_size == sizeof(FlatHeader)) ||
					    !ok(Rule::nested_size, in.total_size == length && length % 8 == 0) ||
					    !ok(Rule::nested_delivery, in.flags == 0 && in.reply_id == 0 &&
					                                   in.route == 0 && in.reply_cap == 0) ||
					    !ok(Rule::nested_caps, in.cap_base == cap)) {
						return false;
					}
					cap += in.cap_count;
				}
				at = next;
			}
			if (!ok(Rule::items_end, at == end)) {
				return false;
			}
		}
		data = round8(end);
		if (!ok(Rule::field_padding, data <= size && all_zero(base + end, data - end))) {
			return false;
		}
	}
	if (!ok(Rule::names_padding,
	        h.data_off == round8(name) && all_zero(base + name, h.data_off - name)) ||
	    !ok(Rule::data_end, data == size && size == uint64_t{h.data_off} + h.data_size) ||
	    !ok(Rule::reply_cap, h.reply_cap == 0 || h.reply_cap == cap + 1)) {
		return false;
	}
	cap += h.reply_cap != 0 ? 1 : 0;
	return ok(Rule::cap_count, cap == h.cap_count && cap == caps && cap <= kMaxCaps);
}

} // namespace BPrivate
