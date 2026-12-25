// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The parts of the ELF64 format that KaOS images use (LLD-10.5 §3.1, §4.5). Names are the
// specification's, shortened.
#pragma once

#include <cstdint>

namespace kaos::elf {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using i64 = std::int64_t;

struct Ehdr {
	u8 ident[16];
	u16 type, machine;
	u32 version;
	u64 entry, phoff, shoff;
	u32 flags;
	u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
static_assert(sizeof(Ehdr) == 64);

struct Phdr {
	u32 type, flags;
	u64 offset, vaddr, paddr, filesz, memsz, align;
};
static_assert(sizeof(Phdr) == 56);

struct Shdr {
	u32 name, type;
	u64 flags, addr, offset, size;
	u32 link, info;
	u64 addralign, entsize;
};
static_assert(sizeof(Shdr) == 64);

struct Sym {
	u32 name;
	u8 info, other;
	u16 shndx;
	u64 value, size;

	u8 type() const { return info & 15; }
	u8 bind() const { return info >> 4; }
	u8 visibility() const { return other & 3; }
	bool defined() const { return shndx != 0; }
};
static_assert(sizeof(Sym) == 24);

struct Rela {
	u64 offset, info;
	i64 addend;

	u32 type() const { return static_cast<u32>(info); }
	u32 symbol() const { return static_cast<u32>(info >> 32); }
};
static_assert(sizeof(Rela) == 24);

struct Dyn {
	i64 tag;
	u64 value;
};
static_assert(sizeof(Dyn) == 16);

struct Verneed {
	u16 version, count;
	u32 file, aux, next;
};
struct Vernaux {
	u32 hash;
	u16 flags, other;
	u32 name, next;
};
struct Verdef {
	u16 version, flags, index, count;
	u32 hash, aux, next;
};
struct Verdaux {
	u32 name, next;
};

inline constexpr u32 kPtLoad = 1, kPtDynamic = 2, kPtInterp = 3, kPtNote = 4, kPtPhdr = 6,
                     kPtTls = 7, kPtRelro = 0x6474e552;
inline constexpr u32 kPfX = 1, kPfW = 2, kPfR = 4;
inline constexpr u32 kShtNobits = 8;
inline constexpr u16 kEtDyn = 3, kEmRiscv = 243;
inline constexpr u32 kEfFloatAbi = 6, kEfFloatDouble = 4;

inline constexpr i64 kDtNull = 0, kDtNeeded = 1, kDtPltRelSz = 2, kDtStrTab = 5, kDtSymTab = 6,
                     kDtRela = 7, kDtRelaSz = 8, kDtRelaEnt = 9, kDtStrSz = 10, kDtSymEnt = 11,
                     kDtInit = 12, kDtFini = 13, kDtSoname = 14, kDtRpath = 15, kDtSymbolic = 16,
                     kDtRel = 17, kDtPltRel = 20, kDtDebug = 21, kDtTextRel = 22, kDtJmpRel = 23,
                     kDtInitArray = 25, kDtFiniArray = 26, kDtInitArraySz = 27, kDtFiniArraySz = 28,
                     kDtRunpath = 29, kDtFlags = 30, kDtPreinitArray = 32, kDtPreinitArraySz = 33,
                     kDtRelrSz = 35, kDtRelr = 36, kDtRelrEnt = 37, kDtGnuHash = 0x6ffffef5,
                     kDtVerSym = 0x6ffffff0, kDtFlags1 = 0x6ffffffb, kDtVerDef = 0x6ffffffc,
                     kDtVerDefNum = 0x6ffffffd, kDtVerNeed = 0x6ffffffe, kDtVerNeedNum = 0x6fffffff;
inline constexpr u64 kDfSymbolic = 2, kDfTextRel = 4, kDfStaticTls = 16;

inline constexpr u32 kR64 = 2, kRRelative = 3, kRJumpSlot = 5, kRTlsDtpMod64 = 7, kRTlsDtpRel64 = 9,
                     kRTlsTpRel64 = 11, kRIRelative = 58;

inline constexpr u8 kSttTls = 6, kSttGnuIfunc = 10, kStbLocal = 0, kStbGlobal = 1, kStbWeak = 2;
inline constexpr u8 kStvInternal = 1, kStvHidden = 2;
inline constexpr u16 kShnAbs = 0xfff1;
inline constexpr u16 kVerHidden = 0x8000, kVerIndex = 0x7fff, kVerFlagBase = 1, kVerFlagWeak = 2;

// §3.1: the descriptor of the note named "KaOS", type 1.
struct AbiNote {
	u32 note_version, abi_version;
	u64 isa_need;
	u32 flags;
	u8 reserved[12];
};
static_assert(sizeof(AbiNote) == 32);
inline constexpr u32 kNoteAbi = 1, kNoteVersion = 1, kNoteDriver = 1, kNoteAddon = 2;

} // namespace kaos::elf
