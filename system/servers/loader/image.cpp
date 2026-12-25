// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "image.hpp"

#include <algorithm>
#include <kaos/abi/calls.h>
#include <kaos/abi/ipc.h>
#include <kaos/bootfs/blake3.hpp>
#include <kaos/loader/boot.hpp>
#include <kaos/loader/protocol.h>
#include <memory>
#include <vector>

namespace kaos::loader {

namespace {

constexpr uint64_t kPage = 4096, kFirstLook = uint64_t{64} * 1024;

std::span<const uint8_t> as_u8(const std::byte* at, uint64_t size)
{
	return {reinterpret_cast<const uint8_t*>(at), size};
}

bool same(const elf::Headers& a, const elf::Headers& b)
{
	bool equal = a.count == b.count && a.entry == b.entry;
	for (uint32_t i = 0; i < a.count && equal; i++) {
		const elf::Segment &x = a.segments[i], &y = b.segments[i];
		equal = x.vaddr == y.vaddr && x.offset == y.offset && x.filesz == y.filesz &&
		        x.memsz == y.memsz && x.write == y.write && x.exec == y.exec;
	}
	return equal;
}

struct Try {
	Source& file;
	Rooms& rooms;
	const elf::Limits& limits;
	uint64_t size = 0;
	FileImage& out;
	ErrorDetail& detail;
	elf::Headers headers;
	std::byte* parts[elf::kSegmentsMax]{};
	// What has been read of the file and is looked at. No byte of it is taken from the file twice,
	// so the digest is of the very program that runs and of the very resources that are read.
	struct Held {
		uint64_t offset, size;
		const std::byte* at;
	};
	std::vector<Held> held;

	uint32_t io(int32_t status) const
	{
		detail.word[0] = static_cast<uint64_t>(int64_t{status});
		return KAOS_LOADER_IO;
	}
	uint32_t bad(elf::Error e) const { return elf_error(e, headers, limits.isa_have, detail); }

	uint32_t run(uint32_t flags)
	{
		// The first look says how large the memories must be, and no more than that.
		auto first = std::make_unique_for_overwrite<std::byte[]>(kFirstLook);
		const uint64_t some = std::min(size, kFirstLook);
		if (const int32_t s = file.read(0, {first.get(), some}); s != 0) {
			return io(s);
		}
		if (const elf::Error e = elf::read_headers({first.get(), some}, size, limits, headers);
		    e != elf::Error::Ok) {
			return bad(e);
		}
		if (const uint32_t error = lay_out(); error != 0) {
			return error;
		}
		for (uint32_t i = 0; i < headers.count; i++) {
			const elf::Segment& s = headers.segments[i];
			for (uint64_t at = 0; at < s.filesz; at += kReadChunk) {
				const uint64_t n = std::min<uint64_t>(kReadChunk, s.filesz - at);
				if (const int32_t st = file.read(s.offset + at, {parts[i] + at, n}); st != 0) {
					return io(st);
				}
			}
		}
#if !defined(KAOS_LOADER_FLAW_FIRST_READ)
		if (const elf::Error e = check_copy(); e != elf::Error::Ok) {
			return bad(e);
		}
#endif
		hash_content();
		for (uint32_t i = 0; i < headers.count; i++) {
			held.push_back({headers.segments[i].offset, headers.segments[i].filesz, parts[i]});
		}
		if ((flags & KAOS_LOAD_RESOURCES) != 0) {
			if (const uint32_t error = resources(); error != 0) {
				return error;
			}
		}
		return (flags & KAOS_LOAD_DIGEST) != 0 ? hash_file() : 0;
	}

	// The bytes from `at` on, to `end` at most: where they are held, or null for some that are
	// not. `end`: how far that goes.
	const std::byte* piece(uint64_t at, uint64_t& end) const
	{
		for (const Held& h : held) {
			if (at >= h.offset && at - h.offset < h.size) {
				end = std::min(end, h.offset + h.size);
				return h.at + (at - h.offset);
			}
		}
		for (const Held& h : held) {
			end = h.size != 0 && h.offset > at ? std::min(end, h.offset) : end;
		}
		return nullptr;
	}

	int32_t fetch(uint64_t offset, std::span<std::byte> to)
	{
		const uint64_t all = offset + to.size();
		for (uint64_t at = offset; at < all;) {
			uint64_t end = all;
			const std::byte* const from = piece(at, end);
			end = from != nullptr ? end : std::min<uint64_t>(end, at + kReadChunk);
			const std::span<std::byte> here = to.subspan(at - offset, end - at);
			if (from != nullptr) {
				std::copy_n(from, here.size(), here.begin());
			} else if (const int32_t s = file.read(at, here); s != 0) {
				return s;
			}
			at = end;
		}
		return 0;
	}

	uint32_t resources()
	{
		const elf::Bytes start{held.front().at, held.front().size}; // it has the header
		elf::Part table, names, found;
		if (const elf::Error e = elf::section_table(start, size, table); e != elf::Error::Ok) {
			return bad(e);
		}
		sections = std::make_unique_for_overwrite<std::byte[]>(table.size);
		if (const int32_t s = fetch(table.offset, {sections.get(), table.size}); s != 0) {
			return io(s);
		}
		const elf::Bytes all{sections.get(), table.size};
		if (table.size == 0) {
			return 0;
		}
		held.push_back({table.offset, table.size, sections.get()});
		if (const elf::Error e = elf::section_names(start, all, size, names); e != elf::Error::Ok) {
			return bad(e);
		}
		strings = std::make_unique_for_overwrite<std::byte[]>(names.size);
		if (const int32_t s = fetch(names.offset, {strings.get(), names.size}); s != 0) {
			return io(s);
		}
		held.push_back({names.offset, names.size, strings.get()});
		const elf::Error e =
		    elf::find_section(all, {strings.get(), names.size}, kResources, size, found);
		if (e != elf::Error::Ok || found.size > kResourcesMax) {
			return bad(e != elf::Error::Ok ? e : elf::Error::BadSection);
		}
		if (found.size == 0) {
			return 0;
		}
		if (!rooms.make(false, (found.size + kPage - 1) / kPage, out.rsrc)) {
			return KAOS_LOADER_NO_MEMORY;
		}
		if (const int32_t s = fetch(found.offset, {out.rsrc.at, found.size}); s != 0) {
			return io(s);
		}
		out.rsrc_size = found.size;
#if !defined(KAOS_LOADER_FLAW_RSRC_APART)
		held.push_back({found.offset, found.size, out.rsrc.at});
#endif
		return 0;
	}
	std::unique_ptr<std::byte[]> sections, strings;

	// Each segment on pages of its own, in one of the two memories.
	uint32_t lay_out()
	{
		uint64_t pages[2] = {0, 0};
		Image& m = out.image;
		m.segment_count = static_cast<uint8_t>(headers.count);
		m.entry = headers.entry;
		m.abi_version = headers.note.abi_version;
		m.note_flags = static_cast<uint16_t>(headers.note.flags);
		m.kind = headers.entry != 0 ? KAOS_IMAGE_PROGRAM : KAOS_IMAGE_LIBRARY;
		bool code = false;
		for (uint32_t i = 0; i < headers.count; i++) {
			const elf::Segment& s = headers.segments[i];
			uint64_t& used = pages[s.exec ? 0 : 1];
			const uint32_t prot = uint32_t{KAOS_PROT_READ} |
			                      (s.write ? uint32_t{KAOS_PROT_WRITE} : 0) |
			                      (s.exec ? uint32_t{KAOS_PROT_EXEC} : 0);
			m.segments[i] = {.vaddr = s.vaddr,
			                 .filesz = static_cast<uint32_t>(s.filesz),
			                 .memsz = static_cast<uint32_t>(s.memsz),
			                 .page = static_cast<uint32_t>(used),
			                 .prot = static_cast<uint8_t>(prot),
			                 .memory = static_cast<uint8_t>(s.exec ? 0 : 1),
			                 .reserved = 0};
			used += (s.vaddr % kPage + s.filesz + kPage - 1) / kPage;
			code = code || (s.exec && s.filesz != 0);
		}
		if (!code) {
			return bad(elf::Error::BadEntry);
		}
		if (std::max(pages[0], pages[1]) > kTextMax / kPage ||
		    !rooms.make(true, pages[0], out.text) ||
		    !rooms.make(false, std::max<uint64_t>(pages[1], 1), out.data)) {
			return KAOS_LOADER_NO_MEMORY;
		}
		for (uint32_t i = 0; i < headers.count; i++) {
			const kaos_image_segment& s = m.segments[i];
			parts[i] = (s.memory == 0 ? out.text : out.data).at + uint64_t{s.page} * kPage +
			           s.vaddr % kPage;
		}
		return 0;
	}

	// The same rules once more, on bytes that stay as they are.
	elf::Error check_copy()
	{
		for (uint32_t i = 0; i < headers.count; i++) {
			const elf::Segment& s = headers.segments[i];
			if (s.offset != 0) {
				continue;
			}
			elf::Headers again;
			if (const elf::Error e = elf::read_headers({parts[i], s.filesz}, size, limits, again);
			    e != elf::Error::Ok) {
				return e;
			}
			if (!same(headers, again)) {
				return elf::Error::BadHeaders;
			}
			headers = again;
			const elf::View v = elf::View::of_parts(headers, parts);
			elf::Dynamic d;
			const elf::Error e = elf::read_dynamic(v, d);
			return e == elf::Error::Ok ? elf::check_relocations(v, d) : e;
		}
		return elf::Error::BadHeaders;
	}

	// The ELF header and the program headers are in the first segment.
	void hash_content()
	{
		bootfs::Blake3 h;
		for (uint32_t i = 0; i < headers.count; i++) {
			const kaos_image_segment& s = out.image.segments[i];
			const uint64_t words[] = {s.vaddr, s.filesz | uint64_t{s.memsz} << 32, s.prot};
			h.update(as_u8(reinterpret_cast<const std::byte*>(words), sizeof words));
			h.update(as_u8(parts[i], s.filesz));
		}
		finish(h, out.content);
	}

	// What is held from there, and the others read.
	uint32_t hash_file()
	{
		bootfs::Blake3 h;
		const auto some = std::make_unique_for_overwrite<std::byte[]>(kReadChunk);
		for (uint64_t at = 0; at < size;) {
			uint64_t end = size;
			const std::byte* from = piece(at, end);
			if (from == nullptr) {
				end = std::min<uint64_t>(end, at + kReadChunk);
				if (const int32_t s = file.read(at, {some.get(), end - at}); s != 0) {
					return io(s);
				}
				from = some.get();
			}
			h.update(as_u8(from, end - at));
			at = end;
		}
		finish(h, out.digest);
		return 0;
	}

	static void finish(const bootfs::Blake3& h, Hash& to)
	{
		uint8_t sum[32];
		h.finish(sum);
		std::copy_n(sum, sizeof sum, to.begin());
	}
};

} // namespace

uint32_t read_image(Source& file, Rooms& rooms, const elf::Limits& limits, uint32_t flags,
                    FileImage& out, ErrorDetail& detail)
{
	uint64_t version = 0, size = 0;
	int32_t s = file.version(version, size);
	for (uint32_t tries = 0; s == 0 && tries < kRetries; tries++) {
		out = {};
		detail = {};
		uint32_t error = KAOS_LOADER_NOT_AN_IMAGE;
		if (size == 0 || size > kFileMax) {
			detail.word[0] = static_cast<uint64_t>(elf::Error::NotElf);
		} else {
			error = Try{.file = file,
			            .rooms = rooms,
			            .limits = limits,
			            .size = size,
			            .out = out,
			            .detail = detail,
			            .headers = {},
			            .held = {},
			            .sections = {},
			            .strings = {}}
			            .run(flags);
		}
		// What was read is one version only if no other has come meanwhile. An error in a file
		// that is being written says nothing of the file either.
		const uint64_t before = version;
#if defined(KAOS_LOADER_FLAW_NO_STAT)
		const int32_t after = 0;
#else
		const int32_t after = file.version(version, size);
#endif
		if (after == 0 && version == before && error == 0) {
			out.version = version;
			return 0;
		}
		rooms.drop(out.text);
		rooms.drop(out.data);
		rooms.drop(out.rsrc);
		if (after == 0 && version == before) {
			return error;
		}
		s = after;
	}
	if (s != 0) {
		detail.word[0] = static_cast<uint64_t>(int64_t{s});
		return KAOS_LOADER_IO;
	}
	detail = {};
	return KAOS_LOADER_CHANGING;
}

} // namespace kaos::loader
