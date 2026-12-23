// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Which driver is for which device (LLD-05.3): the manifests' text, and the table that mkimage
// makes of them and the device_manager reads. No libroot and no heap.
#pragma once

#include <cstddef>
#include <cstdint>
#include <kaos/drivertable/table.h>
#include <kstd/str_view.hpp>
#include <span>

namespace kaos::drivertable {

struct Error {
	kstd::StrView file;
	uint32_t line = 0; // 0: of the whole table
	const char* text = nullptr;
};

// ---- Writing ----------------------------------------------------------------------------------

// What the manifests say so far. Large: not for a stack.
class Builder
{
  public:
	// The table's size, or 0 with an error: two drivers for one device among them. `out` has
	// KAOS_DRIVERS_SIZE_MAX bytes at 8-byte alignment.
	uint32_t finish(std::span<std::byte> out, Error& error);
	uint32_t drivers() const { return drivers_; }

  private:
	friend class Parser;
	struct Where {
		kstd::StrView file;
		uint32_t line = 0;
	};
	struct Match {
		kaos_driver_match m{};
		Where at;
	};
	uint32_t add(kstd::StrView s); // its offset; ~0: no room
	kstd::StrView string(uint32_t at) const { return {strings_ + at}; }
	bool before(const kaos_driver_match& a, const kaos_driver_match& b) const;

	kaos_driver_record records_[KAOS_DRIVERS_MAX]{};
	Match matches_[KAOS_DRIVER_MATCHES_MAX]{};
	uint32_t names_[KAOS_DRIVER_MATCHES_MAX]{};
	char strings_[KAOS_DRIVERS_SIZE_MAX]{};
	uint32_t drivers_ = 0, match_count_ = 0, name_count_ = 0, size_ = 0;
};

// One manifest, or several in one text. `file` names it in errors, and stays as long as `b`.
bool parse(kstd::StrView text, kstd::StrView file, Builder& b, Error& error);

// ---- Reading ----------------------------------------------------------------------------------

inline constexpr uint32_t kNone = ~uint32_t{0};

class DriverTable
{
  public:
	// Null, or what is wrong. The bytes stay as long as the table is used, at 8-byte alignment.
	static const char* open(std::span<const std::byte> bytes, DriverTable& out);

	uint32_t count() const { return header_ != nullptr ? header_->drivers : 0; }
	struct Hit {
		uint32_t driver = kNone;
		uint8_t line = 0; // which of its `match` lines
	};
	Hit find(kstd::StrView compatible) const;
	Hit find_virtio(uint32_t id) const;
	const kaos_driver_record& driver(uint32_t i) const { return records_[i]; }
	kstd::StrView name(uint32_t i) const { return string(records_[i].name); }
	const char* image(uint32_t i) const { return strings_ + records_[i].image; }
	bool names_syscon(uint32_t i, kstd::StrView property) const
	{
		return has(records_[i].first_syscon, records_[i].syscons, property);
	}
	bool ignores(uint32_t i, kstd::StrView property) const
	{
		return has(records_[i].first_ignore, records_[i].ignores, property);
	}

  private:
	kstd::StrView string(uint32_t at) const { return {strings_ + at}; }
	bool has(uint32_t first, uint32_t n, kstd::StrView what) const;
	int order(const kaos_driver_match& m, uint8_t kind, uint32_t value, kstd::StrView s) const;
	Hit look(uint8_t kind, uint32_t value, kstd::StrView s) const;

	const kaos_drivers_header* header_ = nullptr;
	const kaos_driver_record* records_ = nullptr;
	const kaos_driver_match* matches_ = nullptr;
	const uint32_t* names_ = nullptr;
	const char* strings_ = nullptr;
};

} // namespace kaos::drivertable
