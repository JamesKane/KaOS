// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What both ways to an image have of the answer (LLD-03.3 §3.2, §6). No system calls.
#include <kaos/abi/ipc.h>
#include <kaos/loader/boot.hpp>

namespace kaos::loader {

uint32_t elf_error(elf::Error e, const elf::Headers& h, uint64_t isa, ErrorDetail& detail)
{
	if (e == elf::Error::NeedsIsa) {
		detail.word[0] = h.note.isa_need & ~isa;
		return KAOS_LOADER_NEEDS_ISA;
	}
	if (e == elf::Error::WrongAbi) {
		return KAOS_LOADER_NEEDS_ABI;
	}
	detail.word[0] = static_cast<uint64_t>(e);
	return KAOS_LOADER_NOT_AN_IMAGE;
}

uint64_t write_reply(uint64_t* words, const Image& image)
{
	words[0] = image.segment_count | uint64_t{image.kind} << 8 | uint64_t{image.note_flags} << 16 |
	           uint64_t{image.abi_version} << 32;
	words[1] = image.entry;
	words[2] = image.id;
	__builtin_memcpy(&words[3], image.digest, sizeof image.digest);
	words[7] = image.rsrc != 0 ? image.rsrc_size : 0;
	uint64_t* w = &words[KAOS_LOAD_REPLY_SEGMENTS];
	for (uint32_t i = 0; i < image.segment_count; i++) {
		const kaos_image_segment& s = image.segments[i];
		*w++ = s.vaddr;
		*w++ = s.filesz | uint64_t{s.memsz} << 32;
		*w++ = s.page | uint64_t{s.prot} << 32 | uint64_t{s.memory} << 40;
	}
	*w++ = image.text;
	*w++ = image.image;
	if (image.rsrc != 0) {
		*w++ = image.rsrc;
	}
	return kaos_meta(static_cast<uint32_t>(w - words), image.rsrc != 0 ? 3 : 2);
}

} // namespace kaos::loader
