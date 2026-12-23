// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/bootfs/elf.hpp>

namespace kaos::bootfs {

namespace {

struct Ehdr {
	u8 ident[16];
	u16 type;
	u16 machine;
	u32 version;
	u64 entry;
	u64 phoff;
	u64 shoff;
	u32 flags;
	u16 ehsize;
	u16 phentsize;
	u16 phnum;
	u16 shentsize;
	u16 shnum;
	u16 shstrndx;
};
static_assert(sizeof(Ehdr) == 64);

struct Phdr {
	u32 type;
	u32 flags;
	u64 offset;
	u64 vaddr;
	u64 paddr;
	u64 filesz;
	u64 memsz;
	u64 align;
};
static_assert(sizeof(Phdr) == 56);

constexpr u32 kLoad = 1;
constexpr u32 kInterp = 3;
constexpr u32 kExec = 1;
constexpr u32 kWrite = 2;
constexpr u16 kRiscv = 243;
constexpr u32 kMaxHeaders = 32;

ElfError segment_of(const Phdr& p, u64 file_size, UserRange user, Segment& s)
{
	const bool write = (p.flags & kWrite) != 0;
	const bool exec = (p.flags & kExec) != 0;
	if (write && exec) {
		return ElfError::WriteExec;
	}
	if (p.offset % kPage != p.vaddr % kPage || p.offset > file_size ||
	    p.filesz > file_size - p.offset || p.filesz > p.memsz || (!write && p.filesz != p.memsz) ||
	    p.vaddr < user.base || p.vaddr >= user.end || p.memsz > user.end - p.vaddr) {
		return ElfError::BadSegment;
	}
	s = {.va = p.vaddr,
	     .offset = p.offset,
	     .file_size = p.filesz,
	     .mem_size = p.memsz,
	     .write = write,
	     .exec = exec};
	return ElfError::Ok;
}

} // namespace

const char* error_name(ElfError e)
{
	switch (e) {
	case ElfError::Ok:
		return "Ok";
	case ElfError::NotElf:
		return "NotElf";
	case ElfError::NotStatic:
		return "NotStatic";
	case ElfError::BadHeaders:
		return "BadHeaders";
	case ElfError::BadSegment:
		return "BadSegment";
	case ElfError::WriteExec:
		return "WriteExec";
	case ElfError::Overlap:
		return "Overlap";
	case ElfError::TooMany:
		return "TooMany";
	case ElfError::BadEntry:
		return "BadEntry";
	}
	return "?";
}

ElfError load_plan(Bytes file, LoadPlan& out, UserRange user)
{
	Ehdr h{};
	if (file.size() < sizeof h) {
		return ElfError::NotElf;
	}
	__builtin_memcpy(&h, file.data(), sizeof h);
	constexpr u8 kIdent[7] = {0x7f, 'E', 'L', 'F', 2, 1, 1}; // 64-bit, little-endian, version 1
	for (u32 i = 0; i < sizeof kIdent; i++) {
		if (h.ident[i] != kIdent[i]) {
			return ElfError::NotElf;
		}
	}
	if (h.machine != kRiscv) {
		return ElfError::NotElf;
	}
	if (h.type != 2) { // ET_EXEC
		return ElfError::NotStatic;
	}
	const u64 first_page = file.size() < kPage ? file.size() : kPage;
	if (h.phentsize != sizeof(Phdr) || h.phnum == 0 || h.phnum > kMaxHeaders ||
	    h.phoff > first_page || sizeof(Phdr) * u64{h.phnum} > first_page - h.phoff) {
		return ElfError::BadHeaders;
	}
	LoadPlan plan;
	plan.entry = h.entry;
	u64 end = 0; // the first free page above the segments so far
	bool entry_ok = false;
	for (u32 i = 0; i < h.phnum; i++) {
		Phdr p{};
		__builtin_memcpy(&p, file.data() + h.phoff + sizeof(Phdr) * u64{i}, sizeof p);
		if (p.type == kInterp) {
			return ElfError::NotStatic;
		}
		if (p.type != kLoad || p.memsz == 0) {
			continue;
		}
		if (plan.count == kMaxSegments) {
			return ElfError::TooMany;
		}
		Segment& s = plan.segments[plan.count];
		if (const ElfError e = segment_of(p, file.size(), user, s); e != ElfError::Ok) {
			return e;
		}
		if (s.va / kPage * kPage < end) {
			return ElfError::Overlap;
		}
		end = round_up_page(s.va + s.mem_size);
		entry_ok = entry_ok || (s.exec && h.entry >= s.va && h.entry - s.va < s.mem_size);
		plan.count++;
	}
	if (!entry_ok || h.entry % 2 != 0) {
		return ElfError::BadEntry;
	}
	out = plan;
	return ElfError::Ok;
}

} // namespace kaos::bootfs
