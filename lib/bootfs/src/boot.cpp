// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The part of the reader the kernel links: the header and the first program's entry
// (LLD-01.7 §4.2, §4.9).
#include <bit>
#include <kaos/bootfs/bootfs.hpp>

namespace kaos::bootfs {

static_assert(std::endian::native == std::endian::little, "the image is little-endian");

const char* error_name(BootfsError e)
{
	switch (e) {
	case BootfsError::Ok:
		return "Ok";
	case BootfsError::Truncated:
		return "Truncated";
	case BootfsError::BadMagic:
		return "BadMagic";
	case BootfsError::BadVersion:
		return "BadVersion";
	case BootfsError::BadHeaderSize:
		return "BadHeaderSize";
	case BootfsError::BadPageSize:
		return "BadPageSize";
	case BootfsError::BadFlags:
		return "BadFlags";
	case BootfsError::BadCounts:
		return "BadCounts";
	case BootfsError::BadLayout:
		return "BadLayout";
	case BootfsError::BadChecksum:
		return "BadChecksum";
	case BootfsError::ReservedNonZero:
		return "ReservedNonZero";
	case BootfsError::NoInit:
		return "NoInit";
	case BootfsError::BadEntry:
		return "BadEntry";
	case BootfsError::BadName:
		return "BadName";
	case BootfsError::Unsorted:
		return "Unsorted";
	case BootfsError::Duplicate:
		return "Duplicate";
	case BootfsError::BadAttr:
		return "BadAttr";
	case BootfsError::Overlap:
		return "Overlap";
	case BootfsError::BadDigest:
		return "BadDigest";
	}
	return "?";
}

u64 meta_checksum(Bytes meta)
{
	constexpr u32 kField = offsetof(Header, meta_checksum);
	constexpr u8 kZero[8]{};
	Xxh64 x(0);
	x.update(meta.first(kField));
	x.update(kZero);
	x.update(meta.subspan(kField + 8));
	return x.digest();
}

BootfsError validate_header(Bytes prefix, Header& out)
{
	if (prefix.size() < sizeof(Header)) {
		return BootfsError::Truncated;
	}
	Header h;
	__builtin_memcpy(&h, prefix.data(), sizeof h);
	if (h.magic != KAOS_BOOTFS_MAGIC) {
		return BootfsError::BadMagic;
	}
	if (h.version != KAOS_BOOTFS_VERSION) {
		return BootfsError::BadVersion;
	}
	if (h.header_size != sizeof(Header)) {
		return BootfsError::BadHeaderSize;
	}
	if (h.page_size != kPage) {
		return BootfsError::BadPageSize;
	}
	if (h.flags != 0) {
		return BootfsError::BadFlags;
	}
	for (const u8 b : h.reserved) {
		if (b != 0) {
			return BootfsError::ReservedNonZero;
		}
	}
	if (h.entry_count == 0 || h.entry_count > KAOS_BOOTFS_MAX_ENTRIES ||
	    h.attr_count > KAOS_BOOTFS_MAX_ATTRS) {
		return BootfsError::BadCounts;
	}
	// The counts are small and blob_size is bounded first, so nothing below overflows.
	if (h.dir_offset != sizeof(Header) ||
	    h.attr_offset != h.dir_offset + sizeof(Entry) * u64{h.entry_count} ||
	    h.blob_offset != h.attr_offset + sizeof(Attr) * u64{h.attr_count} ||
	    h.blob_size > KAOS_BOOTFS_MAX_META ||
	    h.data_offset != round_up_page(h.blob_offset + h.blob_size) ||
	    h.data_offset > KAOS_BOOTFS_MAX_META || h.total_size % kPage != 0 ||
	    h.total_size < h.data_offset || h.total_size > KAOS_BOOTFS_MAX_IMAGE) {
		return BootfsError::BadLayout;
	}
	if (prefix.size() < h.data_offset) {
		return BootfsError::Truncated;
	}
	if (meta_checksum(prefix.first(h.data_offset)) != h.meta_checksum) {
		return BootfsError::BadChecksum;
	}
	out = h;
	return BootfsError::Ok;
}

BootfsError init_file(Bytes meta, const Header& h, Entry& out)
{
	bool found = false;
	for (u32 i = 0; i < h.entry_count; i++) {
		Entry e;
		__builtin_memcpy(&e, meta.data() + h.dir_offset + sizeof(Entry) * u64{i}, sizeof e);
		if ((e.flags & KAOS_BOOTFS_INIT) == 0) {
			continue;
		}
		if (found || e.flags != (KAOS_BOOTFS_INIT | KAOS_BOOTFS_EXEC) || e.size == 0 ||
		    e.data_offset % kPage != 0 || e.data_offset < h.data_offset ||
		    e.data_offset > h.total_size || e.size > h.total_size - e.data_offset) {
			return BootfsError::BadEntry;
		}
		found = true;
		out = e;
	}
	return found ? BootfsError::Ok : BootfsError::NoInit;
}

} // namespace kaos::bootfs
