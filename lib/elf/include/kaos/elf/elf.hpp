// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What an image may contain (LLD-10.5 §4.5): one reader for the loader service, which has a file,
// and for runtime_loader, which has the image in its place in memory. Input is untrusted: nothing
// is read outside the segments, whatever the tables say. No heap, no libc.
#pragma once

#include "format.hpp"

#include <cstddef>
#include <optional>
#include <span>

namespace kaos::elf {

inline constexpr u64 kPage = 4096;
inline constexpr u32 kSegmentsMax = 6; // LLD-03.3 §2
inline constexpr u64 kAlignMax = u64{2} << 20;
inline constexpr u64 kTlsAlignMax = 4096;
inline constexpr u64 kVaddrMax = u64{1} << 32; // an image's own addresses start at 0

using Bytes = std::span<const std::byte>;

enum class Error : u8 {
	Ok,
	NotElf,         // no ELF header, or not 64-bit little-endian RISC-V
	NotDyn,         // not ET_DYN: position-independent programs and libraries only
	FloatAbi,       // not LP64D
	BadHeaders,     // program headers outside the first segment, or too many
	BadSegment,     // a range outside the file, or offset and address disagree
	WriteExec,      // a segment both writable and executable, or executable and not readable
	SharedPage,     // two segments out of order or on one page
	TooMany,        // more than kSegmentsMax segments
	NoNote,         // no ABI note, or one of another form
	WrongAbi,       // built for another major version
	NeedsIsa,       // needs an extension the machine lacks
	BadTls,         // two PT_TLS, or an alignment above a page
	BadRelro,       // PT_GNU_RELRO outside a writable segment
	BadDynamic,     // no dynamic table, or a table of it outside the segments
	ForbiddenEntry, // DT_TEXTREL, DT_REL, DT_INIT, DT_FINI, DT_RPATH, DT_RUNPATH, DT_SYMBOLIC
	NoHash,         // no DT_GNU_HASH
	BadSymbol,      // a symbol or string outside its table
	BadVersion,     // a version table that does not hold together
	BadReloc,       // a relocation outside the writable segments
	UnknownReloc,   // of a type §4.5 does not list
	BadEntry,       // the entry address is not in an executable segment
	BadSection,     // a section table, or the section asked for, outside the file
};
const char* error_name(Error e);

struct Segment {
	u64 vaddr = 0, offset = 0, filesz = 0, memsz = 0;
	bool write = false, exec = false;

	u64 first_page() const { return vaddr & ~(kPage - 1); }
	u64 end_page() const { return (vaddr + memsz + kPage - 1) & ~(kPage - 1); }
};

struct Range {
	u64 vaddr = 0, size = 0;
};

// The program headers, read and checked.
struct Headers {
	u64 entry = 0;
	u32 count = 0;
	Segment segments[kSegmentsMax]{};
	Range phdrs, dynamic, relro;
	bool has_interp = false;
	bool has_tls = false;
	Range tls; // vaddr and the bytes of the initial image
	u64 tls_memsz = 0;
	u64 tls_align = 1;
	AbiNote note{};

	u64 end() const { return count == 0 ? 0 : segments[count - 1].end_page(); }
	const Segment* find(u64 vaddr, u64 size) const; // whose memory holds all of it
};

struct Limits {
	u32 abi_version = 0; // KAOS_ABI_VERSION; its upper half must agree
	u64 isa_have = 0;    // the support page's isa_common
};

// `file` is the file, or as much of it as holds the headers: `file_size` bounds the segments.
Error read_headers(Bytes file, u64 file_size, const Limits& limits, Headers& out);

// The sections, which no running program needs: for the one with the resources alone (LLD-03.5
// §3.5). Their table and their names are read in turn, for the file may not be in memory.
inline constexpr u32 kSectionsMax = 4096;
inline constexpr u64 kSectionNamesMax = u64{1} << 20;
struct Part { // of the file; nothing if its size is 0
	u64 offset = 0, size = 0;
};
Error section_table(Bytes file, u64 file_size, Part& table); // `file`: it begins with the header
Error section_names(Bytes file, Bytes table, u64 file_size, Part& names);
Error find_section(Bytes table, Bytes names, const char* name, u64 file_size, Part& out);

// An image's bytes by its own addresses.
class View
{
  public:
	View() = default;
	static View of_file(const Headers& h, Bytes file) { return {h, file.data(), false}; }
	static View of_memory(const Headers& h, const std::byte* base) { return {h, base, true}; }
	// Each segment at a place of its own: `parts[i]` is where the first byte of segment i is.
	static View of_parts(const Headers& h, const std::byte* const* parts)
	{
		View v(h, nullptr, false);
		v.parts_ = parts;
		return v;
	}

	// Null unless [vaddr, vaddr + size) lies in the file bytes of one segment.
	const std::byte* at(u64 vaddr, u64 size) const;
	template <class T> const T* table(u64 vaddr, u64 count = 1) const
	{
		if (vaddr % alignof(T) != 0 || count > kVaddrMax / sizeof(T)) {
			return nullptr;
		}
		return reinterpret_cast<const T*>(at(vaddr, count * sizeof(T)));
	}
	const Headers& headers() const { return *headers_; }

  private:
	View(const Headers& h, const std::byte* base, bool mapped)
	    : headers_(&h), base_(base), mapped_(mapped)
	{
	}
	const Headers* headers_ = nullptr;
	const std::byte* base_ = nullptr;
	const std::byte* const* parts_ = nullptr;
	bool mapped_ = false;
};

struct GnuHash {
	u32 bucket_count = 0, first_symbol = 0, bloom_count = 0, bloom_shift = 0;
	const u64* bloom = nullptr;
	const u32* buckets = nullptr;
	const u32* chains = nullptr; // chains[i] is symbol first_symbol + i
};
u32 gnu_hash(const char* name);

// The dynamic table, read and checked: every pointer below holds as many entries as its count says.
struct Dynamic {
	const char* strings = nullptr; // its last byte is 0
	u64 strings_size = 0;
	const Sym* symbols = nullptr;
	u32 symbol_count = 0;
	GnuHash hash;
	const u16* versions = nullptr; // one for each symbol, or null
	u64 verneed = 0, verdef = 0;
	u32 verneed_count = 0, verdef_count = 0;
	const Rela* rela = nullptr;
	const Rela* plt = nullptr;
	const u64* relr = nullptr;
	u64 rela_count = 0, plt_count = 0, relr_count = 0;
	Range preinit, init, fini; // arrays of addresses
	const char* soname = nullptr;
	const Dyn* table = nullptr;
	u32 table_count = 0;
	bool static_tls = false;

	const char* string(u64 offset) const
	{
		return offset < strings_size ? strings + offset : nullptr;
	}
	// The n-th DT_NEEDED's name, or null after the last.
	const char* needed(u32 n) const;
};
// `v` must outlive `out`'s pointers' use only as far as the bytes it views do.
Error read_dynamic(const View& v, Dynamic& out);

// Walks the relocations once: each of a known type, its word in a writable segment, its symbol in
// the table. After this, applying them needs no check.
Error check_relocations(const View& v, const Dynamic& d);

// The version a symbol is defined with or asks for. `file` is null for a definition.
struct Version {
	const char* name = nullptr;
	const char* file = nullptr;
	u32 hash = 0;
	bool weak = false;
};
// Index `index` (without kVerHidden, above 1) in the definitions or the needs.
std::optional<Version> version_of(const View& v, const Dynamic& d, u16 index);

// A symbol this image defines, by GNU hash. With `version`, one of that version; without, the
// default one. Null if there is none.
const Sym* lookup(const View& v, const Dynamic& d, const char* name, u32 hash,
                  const Version* version);

bool same_name(const char* a, const char* b);

} // namespace kaos::elf
