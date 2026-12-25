// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/abi/calls.h>
#include <kaos/abi/ipc.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/status.h>
#include <kaos/abi/syscall.h>
#include <kaos/abi/version.h>
#include <kaos/elf/elf.hpp>
#include <kaos/loader/boot.hpp>

namespace kaos::loader {

namespace {

constexpr uint64_t kPage = KAOS_PAGE_SIZE;

// File pages [first, end) that hold segments of one kind.
struct Pages {
	uint64_t first = ~uint64_t{0}, end = 0;

	void add(const elf::Segment& s)
	{
		const uint64_t from = s.offset / kPage, to = (s.offset + s.filesz + kPage - 1) / kPage;
		first = from < first ? from : first;
		end = to > end ? to : end;
	}
};

// Nothing is copied, so the section has to begin at a page (LLD-03.5 §3.5).
elf::Error find_resources(elf::Bytes file, elf::Part& out)
{
	elf::Part table, names;
	elf::Error e = elf::section_table(file, file.size(), table);
	if (e != elf::Error::Ok || table.size == 0) {
		return e;
	}
	const elf::Bytes sections = file.subspan(table.offset, table.size);
	e = elf::section_names(file, sections, file.size(), names);
	if (e == elf::Error::Ok) {
		e = elf::find_section(sections, file.subspan(names.offset, names.size), ".kaos.rsrc",
		                      file.size(), out);
	}
	return e == elf::Error::Ok && out.offset % kPage != 0 ? elf::Error::BadSection : e;
}

} // namespace

bool BootImages::open(kaos_handle_t memory, bootfs::Bytes mapped, const kaos_support_page* support)
{
	memory_ = memory;
	support_ = support;
	return bootfs::Bootfs::open(mapped, fs_) == bootfs::BootfsError::Ok;
}

bool BootImages::verified(uint32_t index)
{
	if (index < kVerifiedMax &&
	    (__atomic_load_n(&good_[index / 64], __ATOMIC_RELAXED) >> (index % 64) & 1) != 0) {
		return true;
	}
#ifndef KAOS_LOADER_FLAW_DIGEST
	if (!fs_.digest_ok(index)) {
		return false;
	}
#endif
	if (index < kVerifiedMax) {
		__atomic_fetch_or(&good_[index / 64], uint64_t{1} << (index % 64), __ATOMIC_RELAXED);
	}
	return true;
}

uint32_t BootImages::load(kstd::StrView name, uint32_t flags, Image& out, ErrorDetail& detail)
{
	const auto index = fs_.find(name);
	if (!index.has_value()) {
		return KAOS_LOADER_NO_FILE;
	}
	if (!verified(*index)) {
		return KAOS_LOADER_BAD_DIGEST;
	}
	const bootfs::Bytes data = fs_.data(*index);
	const elf::Bytes file = std::as_bytes(data);
	const elf::Limits limits{.abi_version = KAOS_ABI_VERSION, .isa_have = support_->isa_common};
	elf::Headers h;
	elf::Error e = elf::read_headers(file, file.size(), limits, h);
	if (e == elf::Error::Ok) {
		const elf::View v = elf::View::of_file(h, file);
		elf::Dynamic d;
		e = elf::read_dynamic(v, d);
		e = e == elf::Error::Ok ? elf::check_relocations(v, d) : e;
	}
	if (e != elf::Error::Ok) {
		return elf_error(e, h, limits.isa_have, detail);
	}
	Pages text, image;
	for (uint32_t i = 0; i < h.count; i++) {
		(h.segments[i].exec ? text : image).add(h.segments[i]);
	}
	if (text.end == 0) {
		detail.word[0] = static_cast<uint64_t>(elf::Error::BadEntry);
		return KAOS_LOADER_NOT_AN_IMAGE;
	}
	elf::Part rsrc;
	if ((flags & KAOS_LOAD_RESOURCES) != 0) {
		if (e = find_resources(file, rsrc); e != elf::Error::Ok) {
			return elf_error(e, h, limits.isa_have, detail);
		}
	}
	Image r;
	const uint64_t at = fs_.entry(*index).data_offset / kPage;
	const auto slice = [&](const Pages& p, uint32_t rights) {
		return kaos_syscall(KAOS_SYS_MEM, KAOS_MEM_OP_SLICE, memory_, at + p.first, p.end - p.first,
		                    rights | KAOS_RIGHT_GRANT, 0)
		    .r1; // 0 on any error
	};
	r.text = slice(text, uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_MAP_EXEC);
	r.image = slice(image, KAOS_RIGHT_MAP_READ);
	if (rsrc.size != 0) {
		r.rsrc = slice(
		    {.first = rsrc.offset / kPage, .end = (rsrc.offset + rsrc.size + kPage - 1) / kPage},
		    KAOS_RIGHT_MAP_READ);
		r.rsrc_size = rsrc.size;
	}
	if (r.text == 0 || r.image == 0 || (r.rsrc == 0 && rsrc.size != 0)) {
		close(r);
		return KAOS_LOADER_NO_MEMORY;
	}
	r.id = uint64_t{*index} + 1;
	r.entry = h.entry;
	r.abi_version = h.note.abi_version;
	r.note_flags = static_cast<uint16_t>(h.note.flags);
	r.kind = h.entry != 0 ? KAOS_IMAGE_PROGRAM : KAOS_IMAGE_LIBRARY;
	r.segment_count = static_cast<uint8_t>(h.count);
	for (uint32_t i = 0; i < h.count; i++) {
		const elf::Segment& s = h.segments[i];
		const uint32_t prot = uint32_t{KAOS_PROT_READ} | (s.write ? uint32_t{KAOS_PROT_WRITE} : 0) |
		                      (s.exec ? uint32_t{KAOS_PROT_EXEC} : 0);
		r.segments[i] = {
		    .vaddr = s.vaddr,
		    .filesz = static_cast<uint32_t>(s.filesz),
		    .memsz = static_cast<uint32_t>(s.memsz),
		    .page = static_cast<uint32_t>(s.offset / kPage - (s.exec ? text : image).first),
		    .prot = static_cast<uint8_t>(prot),
		    .memory = static_cast<uint8_t>(s.exec ? 0 : 1),
		    .reserved = 0};
	}
	if ((flags & KAOS_LOAD_DIGEST) != 0) {
		__builtin_memcpy(r.digest, fs_.entry(*index).digest, sizeof r.digest);
	}
	out = r;
	return 0;
}

uint64_t BootImages::serve(uint64_t* words, uint64_t meta, uint64_t& reply_meta, Image& image)
{
	// The words may change under us no more: the page is this thread's.
	const uint64_t length = words[1], count = kaos_meta_words(meta);
	ErrorDetail detail;
	uint32_t error = KAOS_LOADER_BAD_REQUEST;
	image = {};
#ifdef KAOS_LOADER_FLAW_LENGTH
	const bool good = count != 0;
#else
	const bool good = count >= 2 && length <= KAOS_LOAD_NAME_MAX && 2 + (length + 7) / 8 == count;
#endif
	if (good) {
		error = load({reinterpret_cast<const char*>(&words[2]), length},
		             static_cast<uint32_t>(words[0]), image, detail);
	}
	if (error != 0) {
		words[0] = detail.word[0];
		words[1] = detail.word[1];
		reply_meta = kaos_meta(2, 0);
		return error;
	}
	reply_meta = write_reply(words, image);
	return 0;
}

void BootImages::close(Image& image)
{
	for (kaos_handle_t* h : {&image.text, &image.image, &image.rsrc}) {
		if (*h != 0) {
			(void)kaos_syscall(KAOS_SYS_CAP_CLOSE, *h, 0, 0, 0, 0, 0);
			*h = 0;
		}
	}
}

} // namespace kaos::loader
