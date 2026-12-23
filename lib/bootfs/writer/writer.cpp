// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// KAOS_BOOTFS_FLAW_PADDING (the control of bootfs.reproducible) leaves the gaps unwritten.
#include "writer.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <kaos/bootfs/blake3.hpp>
#include <kaos/bootfs/elf.hpp>
#include <random>

#ifndef KAOS_BOOTFS_FLAW_PADDING
#define KAOS_BOOTFS_FLAW_PADDING 0
#endif

namespace kaos::bootfs {

namespace {

kstd::StrView view(std::string_view s)
{
	return {s.data(), s.size()};
}
Bytes bytes(std::string_view s)
{
	return {reinterpret_cast<const u8*>(s.data()), s.size()};
}

template <class T> void put(std::vector<u8>& image, u64 at, const T& v)
{
	std::memcpy(image.data() + at, &v, sizeof v);
}

void put_bytes(std::vector<u8>& image, u64 at, Bytes b)
{
	std::ranges::copy(b, image.begin() + std::ptrdiff_t(at));
}

} // namespace

std::string Writer::add_file(std::string_view path, std::vector<u8> data, u16 flags)
{
	if (!valid_path(view(path))) {
		return "not a valid path";
	}
	for (const FileSpec& f : files_) {
		if (f.path == path) {
			return "path already used";
		}
		if (f.path.starts_with(std::string(path) + "/") || path.starts_with(f.path + "/")) {
			return "path is a file and a directory";
		}
		if ((u32{f.flags} & u32{flags} & KAOS_BOOTFS_INIT) != 0) {
			return "a second init";
		}
	}
	files_.push_back(
	    {.path = std::string(path), .flags = flags, .data = std::move(data), .attrs = {}});
	return "";
}

std::string Writer::add_attr(std::string_view path, std::string_view name, u32 type,
                             std::vector<u8> value)
{
	const auto f = std::ranges::find(files_, path, &FileSpec::path);
	if (f == files_.end()) {
		return "attribute of a file not added yet";
	}
	if (name.empty() || name.size() > KAOS_BOOTFS_MAX_ATTR_NAME ||
	    !valid_utf8(bytes(name), false)) {
		return "not a valid attribute name";
	}
	if (std::ranges::find(f->attrs, name, &AttrSpec::name) != f->attrs.end()) {
		return "attribute already set";
	}
	if (value.size() > KAOS_BOOTFS_MAX_ATTR_VALUE) {
		return "attribute value too long";
	}
	f->attrs.push_back({.name = std::string(name), .type = type, .value = std::move(value)});
	return "";
}

std::string Writer::write(std::string_view canonical, std::vector<u8>& image) const
{
	// Directory order: by name. The blob follows it, names first.
	std::vector<u32> order;
	std::size_t attr_count = 0;
	std::size_t blob_size = 0;
	order.reserve(files_.size());
	for (u32 i = 0; i < files_.size(); i++) {
		order.push_back(i);
		attr_count += files_[i].attrs.size();
		blob_size += files_[i].path.size();
		for (const AttrSpec& a : files_[i].attrs) {
			blob_size += a.name.size() + a.value.size();
		}
	}
	std::ranges::sort(order, [&](u32 a, u32 b) {
		return compare_names(view(files_[a].path), view(files_[b].path)) < 0;
	});

	Header h{};
	h.magic = KAOS_BOOTFS_MAGIC;
	h.version = KAOS_BOOTFS_VERSION;
	h.header_size = sizeof(Header);
	h.page_size = kPage;
	h.entry_count = u32(files_.size());
	h.attr_count = u32(attr_count);
	h.dir_offset = sizeof(Header);
	h.attr_offset = h.dir_offset + sizeof(Entry) * files_.size();
	h.blob_offset = h.attr_offset + sizeof(Attr) * attr_count;
	h.blob_size = blob_size;
	h.data_offset = round_up_page(h.blob_offset + blob_size);
	if (files_.empty() || files_.size() > KAOS_BOOTFS_MAX_ENTRIES ||
	    attr_count > KAOS_BOOTFS_MAX_ATTRS || h.data_offset > KAOS_BOOTFS_MAX_META) {
		return "no file, or too many files, attributes or bytes of names and attributes";
	}
	std::vector<u64> data_at;
	data_at.reserve(files_.size());
	u64 end = h.data_offset;
	for (const FileSpec& f : files_) {
		data_at.push_back(end);
		end += round_up_page(f.data.size());
	}
	h.total_size = end;
	if (end > KAOS_BOOTFS_MAX_IMAGE) {
		return "the image is over 1 GiB";
	}

	u8 gap = 0;
#if KAOS_BOOTFS_FLAW_PADDING
	std::random_device rd;
	do {
		gap = u8(rd());
	} while (gap == 0);
#endif
	image.assign(end, gap);
	Blake3 id;
	id.update(bytes(canonical));
	std::vector<Entry> entries(files_.size());
	for (std::size_t i = 0; i < files_.size(); i++) {
		Blake3 b;
		b.update(files_[i].data);
		b.finish(entries[i].digest);
		id.update(entries[i].digest);
		put_bytes(image, data_at[i], files_[i].data);
	}
	u8 id_all[Blake3::kOut];
	id.finish(id_all);
	std::ranges::copy(Bytes(id_all).first(sizeof h.build_id), h.build_id);

	u32 blob = 0;
	const auto add_blob = [&](Bytes b) {
		put_bytes(image, h.blob_offset + blob, b);
		const u32 at = blob;
		blob += u32(b.size());
		return at;
	};
	std::vector<u32> name_at(files_.size());
	for (const u32 i : order) {
		name_at[i] = add_blob(bytes(files_[i].path));
	}
	u32 attr = 0;
	for (u32 n = 0; n < order.size(); n++) {
		const FileSpec& f = files_[order[n]];
		Entry& e = entries[order[n]];
		e.data_offset = data_at[order[n]];
		e.size = f.data.size();
		e.name_offset = name_at[order[n]];
		e.name_len = u16(f.path.size());
		e.flags = f.flags;
		e.attr_first = attr;
		e.attr_count = u16(f.attrs.size());
		put(image, h.dir_offset + sizeof(Entry) * n, e);
		std::vector<const AttrSpec*> sorted;
		sorted.reserve(f.attrs.size());
		for (const AttrSpec& a : f.attrs) {
			sorted.push_back(&a);
		}
		std::ranges::sort(sorted, [](const AttrSpec* a, const AttrSpec* b) {
			return compare_names(view(a->name), view(b->name)) < 0;
		});
		for (const AttrSpec* a : sorted) {
			Attr r{};
			r.name_len = u16(a->name.size());
			r.name_offset = add_blob(bytes(a->name));
			r.type = a->type;
			r.value_size = u32(a->value.size());
			r.value_offset = add_blob(a->value);
			put(image, h.attr_offset + sizeof(Attr) * attr++, r);
		}
	}
	put(image, 0, h);
	h.meta_checksum = meta_checksum(Bytes(image).first(h.data_offset));
	put(image, 0, h);
	return "";
}

std::string verify(Bytes image, UserRange user)
{
	Bootfs b;
	u32 where = 0;
	if (const BootfsError e = Bootfs::open(image, b, &where); e != BootfsError::Ok) {
		return std::string(error_name(e)) + " (entry " + std::to_string(where) + ")";
	}
	if (image.size() != b.header().total_size) {
		return "bytes after the image";
	}
	const auto zeros = [&](u64 from, u64 to) {
		return std::ranges::all_of(image.subspan(from, to - from), [](u8 x) { return x == 0; });
	};
	const Header& h = b.header();
	bool clean = zeros(h.blob_offset + h.blob_size, h.data_offset);
	for (u32 i = 0; i < b.count(); i++) {
		const Entry e = b.entry(i);
		const std::string name(b.name(i).data(), b.name(i).size());
		if (!b.digest_ok(i)) {
			return std::string(error_name(BootfsError::BadDigest)) + ": " + name;
		}
		clean = clean && zeros(e.data_offset + e.size, round_up_page(e.data_offset + e.size));
		LoadPlan plan;
		if ((e.flags & KAOS_BOOTFS_INIT) != 0) {
			if (const ElfError r = load_plan(b.data(i), plan, user); r != ElfError::Ok) {
				return name + " cannot be the first program: " + error_name(r);
			}
		}
	}
	return clean || KAOS_BOOTFS_FLAW_PADDING != 0 ? "" : "a gap is not zero";
}

std::string read_file(const std::string& path, std::vector<u8>& out)
{
	std::ifstream f(path, std::ios::binary);
	if (!f) {
		return "cannot read " + path;
	}
	out.assign(std::istreambuf_iterator<char>(f), {});
	return f.bad() ? "cannot read " + path : "";
}

} // namespace kaos::bootfs
