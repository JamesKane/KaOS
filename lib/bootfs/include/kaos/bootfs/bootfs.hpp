// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The boot image's reader (LLD-01.7 §4.2 to §4.4, §4.9). The records are the ABI's
// (kaos/abi/bootfs.h). Everything works on a span over the image, checks each offset against it
// and allocates nothing. The kernel uses validate_header and init_file only; user space and the
// builder open a Bootfs, which checks every table first.
#pragma once

#include "xxh64.hpp"

#include <cstddef>
#include <cstdint>
#include <kaos/abi/bootfs.h>
#include <kstd/str_view.hpp>
#include <optional>
#include <span>

namespace kaos::bootfs {

using Header = kaos_bootfs_header;
using Entry = kaos_bootfs_entry;
using Attr = kaos_bootfs_attr;
using Bytes = std::span<const u8>;

inline constexpr u64 kPage = KAOS_BOOTFS_PAGE;

enum class BootfsError : u8 {
	Ok,
	Truncated,
	BadMagic,
	BadVersion,
	BadHeaderSize,
	BadPageSize,
	BadFlags,
	BadCounts,
	BadLayout,
	BadChecksum,
	ReservedNonZero,
	NoInit, // init_file only
	// The rest are from the tables.
	BadEntry,
	BadName,
	Unsorted,
	Duplicate,
	BadAttr,
	Overlap,
	BadDigest,
};
const char* error_name(BootfsError e);

constexpr u64 round_up_page(u64 x)
{
	return (x + kPage - 1) & ~(kPage - 1);
}

// The checksum of the metadata [0, data_offset), its own field read as zero.
u64 meta_checksum(Bytes meta);

// `prefix` is the image, or its first data_offset bytes and more.
BootfsError validate_header(Bytes prefix, Header& out);

// The entry flagged INIT, checked as far as the kernel relies on it. `meta` has the metadata of a
// header that validate_header accepted.
BootfsError init_file(Bytes meta, const Header& h, Entry& out);

// Every entry and attribute (§4.3). `where`, if given, is the entry a failure is about.
BootfsError validate_tables(Bytes image, const Header& h, u32* where = nullptr);

struct AttrView {
	kstd::StrView name;
	u32 type;
	Bytes value;
};

class Bootfs
{
  public:
	static BootfsError open(Bytes image, Bootfs& out, u32* where = nullptr);

	u32 count() const { return h_.entry_count; }
	const Header& header() const { return h_; }
	Entry entry(u32 index) const;
	kstd::StrView name(u32 index) const;
	Bytes data(u32 index) const;
	std::optional<u32> find(kstd::StrView path) const;
	u32 attr_count(u32 index) const { return entry(index).attr_count; }
	AttrView attr_at(u32 index, u32 n) const;
	std::optional<AttrView> attr(u32 index, kstd::StrView name) const;
	bool digest_ok(u32 index) const; // hashes the file

  private:
	Bytes image_;
	Header h_{};
};

// Is `path` a name an entry may have (§3.3)?
bool valid_path(kstd::StrView path);
bool valid_utf8(Bytes s, bool allow_controls);
// By unsigned bytes, then length: < 0, 0, > 0.
int compare_names(kstd::StrView a, kstd::StrView b);

} // namespace kaos::bootfs
