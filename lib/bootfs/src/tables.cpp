// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The tables' checks and the lookups (LLD-01.7 §4.3, §4.4), for user space and the builder.
//
// KAOS_BOOTFS_FLAW_NO_ATTR_BOUND (the fuzz test's control) leaves out the check that an entry's
// attributes are inside the attribute table.
#include <kaos/bootfs/blake3.hpp>
#include <kaos/bootfs/bootfs.hpp>

#ifndef KAOS_BOOTFS_FLAW_NO_ATTR_BOUND
#define KAOS_BOOTFS_FLAW_NO_ATTR_BOUND 0
#endif

namespace kaos::bootfs {

namespace {

// The tables of an image whose header is good: every offset below is inside the metadata.
struct Tables {
	Bytes image;
	const Header& h;

	Entry entry(u32 i) const
	{
		Entry e;
		__builtin_memcpy(&e, image.data() + h.dir_offset + sizeof(Entry) * u64{i}, sizeof e);
		return e;
	}
	Attr attr(u32 i) const
	{
		Attr a;
		__builtin_memcpy(&a, image.data() + h.attr_offset + sizeof(Attr) * u64{i}, sizeof a);
		return a;
	}
	bool in_blob(u64 offset, u64 size) const
	{
		return offset <= h.blob_size && size <= h.blob_size - offset;
	}
	Bytes blob(u64 offset, u64 size) const { return image.subspan(h.blob_offset + offset, size); }
	kstd::StrView text(u64 offset, u64 size) const
	{
		return {reinterpret_cast<const char*>(image.data() + h.blob_offset + offset), size};
	}
	kstd::StrView name(const Entry& e) const { return text(e.name_offset, e.name_len); }
	kstd::StrView name(const Attr& a) const { return text(a.name_offset, a.name_len); }

	std::optional<u32> find(kstd::StrView path) const
	{
		u32 lo = 0;
		u32 hi = h.entry_count;
		while (lo < hi) {
			const u32 mid = lo + (hi - lo) / 2;
			const int c = compare_names(name(entry(mid)), path);
			if (c == 0) {
				return mid;
			}
			if (c < 0) {
				lo = mid + 1;
			} else {
				hi = mid;
			}
		}
		return std::nullopt;
	}

	BootfsError check_entry(const Entry& e) const
	{
		constexpr u32 kKnown =
		    u32{KAOS_BOOTFS_EXEC} | u32{KAOS_BOOTFS_CONFIG} | u32{KAOS_BOOTFS_INIT};
		if (e.reserved != 0) {
			return BootfsError::ReservedNonZero;
		}
		if ((e.flags & ~kKnown) != 0 ||
		    ((e.flags & KAOS_BOOTFS_INIT) != 0 && (e.flags & KAOS_BOOTFS_EXEC) == 0) ||
		    e.data_offset % kPage != 0 || e.data_offset < h.data_offset ||
		    e.data_offset > h.total_size || e.size > h.total_size - e.data_offset) {
			return BootfsError::BadEntry;
		}
		if (!in_blob(e.name_offset, e.name_len) || !valid_path(name(e))) {
			return BootfsError::BadName;
		}
		return BootfsError::Ok;
	}

	BootfsError check_attr(const Attr& a) const
	{
		if (a.reserved != 0 || a.reserved2 != 0) {
			return BootfsError::ReservedNonZero;
		}
		if (a.name_len == 0 || a.name_len > KAOS_BOOTFS_MAX_ATTR_NAME ||
		    !in_blob(a.name_offset, a.name_len) ||
		    !valid_utf8(blob(a.name_offset, a.name_len), false) ||
		    a.value_size > KAOS_BOOTFS_MAX_ATTR_VALUE || !in_blob(a.value_offset, a.value_size)) {
			return BootfsError::BadAttr;
		}
		bool ok = false;
		switch (a.type) {
		case KAOS_BOOTFS_TYPE_INT32:
			ok = a.value_size == 4;
			break;
		case KAOS_BOOTFS_TYPE_INT64:
			ok = a.value_size == 8;
			break;
		case KAOS_BOOTFS_TYPE_RAW:
			ok = true;
			break;
		case KAOS_BOOTFS_TYPE_STRING:
		case KAOS_BOOTFS_TYPE_MIME_STRING:
			ok = valid_utf8(blob(a.value_offset, a.value_size), true);
			break;
		default:
			break;
		}
		return ok ? BootfsError::Ok : BootfsError::BadAttr;
	}

	BootfsError check_attrs(const Entry& e) const
	{
		for (u32 n = 0; n < e.attr_count; n++) {
			const Attr a = attr(e.attr_first + n);
			if (const BootfsError r = check_attr(a); r != BootfsError::Ok) {
				return r;
			}
			if (n != 0) {
				const int c = compare_names(name(attr(e.attr_first + n - 1)), name(a));
				if (c >= 0) {
					return c == 0 ? BootfsError::Duplicate : BootfsError::Unsorted;
				}
			}
		}
		return BootfsError::Ok;
	}

	// Is a directory of this path itself a file? The names are checked and sorted by now.
	bool under_a_file(kstd::StrView path) const
	{
		for (std::size_t at = path.find('/'); at != kstd::StrView::npos;
		     at = path.find('/', at + 1)) {
			if (find(path.substr(0, at))) {
				return true;
			}
		}
		return false;
	}

	// The files tile [data_offset, total_size) (§3.3).
	bool tiled() const
	{
		u64 sum = 0;
		for (u32 i = 0; i < h.entry_count; i++) {
			sum += round_up_page(entry(i).size);
		}
		if (sum != h.total_size - h.data_offset) {
			return false;
		}
		u32 hint = 0; // where the search starts: name order often is data order
		for (u64 at = h.data_offset; at != h.total_size;) {
			u32 n = 0;
			for (; n < h.entry_count; n++, hint = hint + 1 == h.entry_count ? 0 : hint + 1) {
				const Entry e = entry(hint);
				if (e.data_offset == at && e.size != 0) {
					at += round_up_page(e.size);
					break;
				}
			}
			if (n == h.entry_count) {
				return false;
			}
		}
		return true;
	}
};

} // namespace

int compare_names(kstd::StrView a, kstd::StrView b)
{
	const std::size_t n = a.size() < b.size() ? a.size() : b.size();
	for (std::size_t i = 0; i < n; i++) {
		if (a[i] != b[i]) {
			return u8(a[i]) < u8(b[i]) ? -1 : 1;
		}
	}
	return a.size() == b.size() ? 0 : (a.size() < b.size() ? -1 : 1);
}

bool valid_utf8(Bytes s, bool allow_controls)
{
	for (std::size_t i = 0; i < s.size();) {
		const u32 c = s[i++];
		if (c < 0x80) {
			if (c == 0 || (!allow_controls && (c < 0x20 || c == 0x7F))) {
				return false;
			}
			continue;
		}
		const u32 more = c >= 0xF0 ? 3 : (c >= 0xE0 ? 2 : 1);
		if (c < 0xC2 || c > 0xF4 || s.size() - i < more) {
			return false;
		}
		u32 cp = c & (0x3Fu >> more);
		for (u32 k = 0; k < more; k++) {
			const u32 t = s[i++];
			if ((t & 0xC0) != 0x80) {
				return false;
			}
			cp = cp << 6 | (t & 0x3F);
		}
		constexpr u32 kLeast[4] = {0, 0x80, 0x800, 0x10000};
		if (cp < kLeast[more] || cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000)) {
			return false;
		}
	}
	return true;
}

bool valid_path(kstd::StrView path)
{
	if (path.empty() || path.size() > KAOS_BOOTFS_MAX_PATH ||
	    !valid_utf8({reinterpret_cast<const u8*>(path.data()), path.size()}, false)) {
		return false;
	}
	for (std::size_t at = 0;;) {
		const std::size_t slash = path.find('/', at);
		const std::size_t end = slash == kstd::StrView::npos ? path.size() : slash;
		const kstd::StrView part = path.substr(at, end - at);
		if (part.empty() || part == "." || part == "..") {
			return false;
		}
		if (slash == kstd::StrView::npos) {
			return true;
		}
		at = slash + 1;
	}
}

BootfsError validate_tables(Bytes image, const Header& h, u32* where)
{
	if (image.size() < h.total_size) {
		return BootfsError::Truncated;
	}
	const Tables t{image, h};
	u32 at = 0;
	const auto fail = [&](BootfsError e) {
		if (where != nullptr) {
			*where = at;
		}
		return e;
	};
	u32 attrs = 0;
	u32 inits = 0;
	for (; at < h.entry_count; at++) {
		const Entry e = t.entry(at);
		if (const BootfsError r = t.check_entry(e); r != BootfsError::Ok) {
			return fail(r);
		}
		if (at != 0) {
			const int c = compare_names(t.name(t.entry(at - 1)), t.name(e));
			if (c >= 0) {
				return fail(c == 0 ? BootfsError::Duplicate : BootfsError::Unsorted);
			}
		}
		if ((e.flags & KAOS_BOOTFS_INIT) != 0 && ++inits > 1) {
			return fail(BootfsError::BadEntry);
		}
#if !KAOS_BOOTFS_FLAW_NO_ATTR_BOUND
		if (e.attr_first != attrs || e.attr_count > h.attr_count - attrs) {
			return fail(BootfsError::BadAttr);
		}
#endif
		attrs += e.attr_count;
		if (const BootfsError r = t.check_attrs(e); r != BootfsError::Ok) {
			return fail(r);
		}
	}
	if (attrs != h.attr_count) {
		return fail(BootfsError::BadAttr);
	}
	for (at = 0; at < h.entry_count; at++) {
		if (t.under_a_file(t.name(t.entry(at)))) {
			return fail(BootfsError::BadName);
		}
	}
	return t.tiled() ? BootfsError::Ok : fail(BootfsError::Overlap);
}

BootfsError Bootfs::open(Bytes image, Bootfs& out, u32* where)
{
	Bootfs b;
	if (const BootfsError r = validate_header(image, b.h_); r != BootfsError::Ok) {
		return r;
	}
	if (const BootfsError r = validate_tables(image, b.h_, where); r != BootfsError::Ok) {
		return r;
	}
	b.image_ = image.first(b.h_.total_size);
	out = b;
	return BootfsError::Ok;
}

Entry Bootfs::entry(u32 index) const
{
	return Tables{image_, h_}.entry(index);
}

kstd::StrView Bootfs::name(u32 index) const
{
	const Tables t{image_, h_};
	return t.name(t.entry(index));
}

Bytes Bootfs::data(u32 index) const
{
	const Entry e = entry(index);
	return image_.subspan(e.data_offset, e.size);
}

std::optional<u32> Bootfs::find(kstd::StrView path) const
{
	return Tables{image_, h_}.find(path);
}

AttrView Bootfs::attr_at(u32 index, u32 n) const
{
	const Tables t{image_, h_};
	const Attr a = t.attr(t.entry(index).attr_first + n);
	return {.name = t.name(a), .type = a.type, .value = t.blob(a.value_offset, a.value_size)};
}

std::optional<AttrView> Bootfs::attr(u32 index, kstd::StrView name) const
{
	const u32 n = attr_count(index);
	for (u32 i = 0; i < n; i++) {
		const AttrView a = attr_at(index, i);
		if (a.name == name) {
			return a;
		}
	}
	return std::nullopt;
}

bool Bootfs::digest_ok(u32 index) const
{
	Blake3 b;
	b.update(data(index));
	u8 got[Blake3::kOut];
	b.finish(got);
	const Entry e = entry(index);
	return __builtin_memcmp(got, e.digest, sizeof got) == 0;
}

} // namespace kaos::bootfs
