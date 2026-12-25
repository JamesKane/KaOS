// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The section `.kaos.rsrc` of an executable (LLD-03.5 §3.5), which anybody may have written: open()
// looks at all of it once, and what find() gives lies inside it. No heap and no libroot.
#pragma once

#include <cstdint>
#include <cstring>
#include <string_view>

namespace kaos::resources {

inline constexpr uint32_t kMagic = 0x4353524B; // "KRSC"
inline constexpr uint32_t kVersion = 1;
inline constexpr uint32_t kCountMax = 65536;

struct Header {
	uint32_t magic, version, count, total; // total: bytes, all of them
};
struct Entry {
	uint32_t type;
	int32_t id;
	uint32_t name, name_length; // without its NUL
	uint32_t data, size;        // at a multiple of 8
	uint64_t reserved;          // 0
};
static_assert(sizeof(Header) == 16 && sizeof(Entry) == 32);

struct Item {
	uint32_t type = 0;
	int32_t id = 0;
	std::string_view name;
	const void* data = nullptr;
	size_t size = 0;
};

class Section
{
  public:
	// `bytes` stay the caller's, for as long as this is used, and do not change. False: nothing is
	// in it. What follows `total` is not looked at: a section comes in whole pages.
	bool open(const void* bytes, size_t size)
	{
		count_ = 0;
		bytes_ = static_cast<const char*>(bytes);
		Header h{};
		if (bytes == nullptr || size < sizeof h) {
			return false;
		}
		std::memcpy(&h, bytes, sizeof h);
		if (h.magic != kMagic || h.version != kVersion || h.total > size || h.count > kCountMax ||
		    h.total < sizeof h + uint64_t(h.count) * sizeof(Entry)) {
			return false;
		}
		for (uint32_t i = 0; i < h.count; i++) {
			const Entry e = entry(i);
			const bool fits =
			    uint64_t(e.name) + e.name_length < h.total && uint64_t(e.data) + e.size <= h.total;
			if (!fits || e.data % 8 != 0 || e.reserved != 0 ||
			    bytes_[e.name + e.name_length] != 0 ||
			    std::memchr(bytes_ + e.name, 0, e.name_length) != nullptr) {
				return false;
			}
			if (const Entry before = i > 0 ? entry(i - 1) : Entry{};
			    i > 0 && (before.type > e.type || (before.type == e.type && before.id >= e.id))) {
				return false;
			}
		}
		count_ = h.count;
		return true;
	}

	uint32_t count() const { return count_; }
	Item at(uint32_t i) const
	{
		const Entry e = entry(i);
		return {e.type, e.id, {bytes_ + e.name, e.name_length}, bytes_ + e.data, e.size};
	}
	bool find(uint32_t type, int32_t id, Item& out) const
	{
		uint32_t low = 0, high = count_;
		while (low < high) {
			const uint32_t middle = low + (high - low) / 2;
			const Entry e = entry(middle);
			if (e.type < type || (e.type == type && e.id < id)) {
				low = middle + 1;
			} else {
				high = middle;
			}
		}
		if (low == count_) {
			return false;
		}
		out = at(low);
		return out.type == type && out.id == id;
	}
	bool find(uint32_t type, std::string_view name, Item& out) const
	{
		for (uint32_t i = 0; i < count_; i++) {
			out = at(i);
			if (out.type == type && out.name == name) {
				return true;
			}
		}
		return false;
	}

  private:
	Entry entry(uint32_t i) const
	{
		Entry e{};
		std::memcpy(&e, bytes_ + sizeof(Header) + size_t(i) * sizeof e, sizeof e);
		return e;
	}
	const char* bytes_ = nullptr;
	uint32_t count_ = 0;
};

} // namespace kaos::resources
