// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/elf/elf.hpp>

namespace kaos::elf {

namespace {

constexpr u32 kPhdrsMax = 32;
constexpr u32 kVersionsMax =
    4096; // entries of one image: a hostile table must not take quadratic time

template <class T> T load(const std::byte* p)
{
	T v{};
	__builtin_memcpy(&v, p, sizeof v);
	return v;
}

bool fits(u64 offset, u64 size, u64 limit)
{
	return offset <= limit && size <= limit - offset;
}

Error read_segment(const Phdr& p, u64 file_size, Headers& out)
{
	if ((p.flags & kPfX) != 0 && (p.flags & (kPfW | kPfR)) != kPfR) {
		return Error::WriteExec;
	}
	if (out.count == kSegmentsMax) {
		return Error::TooMany;
	}
	if (p.align > kAlignMax || p.offset % kPage != p.vaddr % kPage || p.filesz > p.memsz ||
	    !fits(p.offset, p.filesz, file_size) || !fits(p.vaddr, p.memsz, kVaddrMax) ||
	    ((p.flags & kPfW) == 0 && p.filesz != p.memsz)) {
		return Error::BadSegment;
	}
	Segment& s = out.segments[out.count];
	s = {.vaddr = p.vaddr,
	     .offset = p.offset,
	     .filesz = p.filesz,
	     .memsz = p.memsz,
	     .write = (p.flags & kPfW) != 0,
	     .exec = (p.flags & kPfX) != 0};
	if (s.first_page() < out.end()) {
		return Error::SharedPage;
	}
	// An executable page may hold nothing else of the file, or its reader could run it.
	for (u32 i = 0; i < out.count; i++) {
		const Segment& o = out.segments[i];
		if (!s.exec && !o.exec) {
			continue;
		}
		const u64 first = s.offset / kPage, last = (s.offset + s.filesz + kPage - 1) / kPage;
		const u64 o_first = o.offset / kPage, o_last = (o.offset + o.filesz + kPage - 1) / kPage;
		if (s.filesz != 0 && o.filesz != 0 && first < o_last && o_first < last) {
			return Error::SharedPage;
		}
	}
	out.count++;
	return Error::Ok;
}

Error read_note(Bytes file, const Phdr& p, bool& found, AbiNote& out)
{
	if (!fits(p.offset, p.filesz, file.size())) {
		return Error::NoNote;
	}
	u64 at = p.offset;
	const u64 end = p.offset + p.filesz;
	while (end - at >= 12) {
		const u32 name = load<u32>(&file[at]), desc = load<u32>(&file[at + 4]),
		          type = load<u32>(&file[at + 8]);
		const u64 desc_at = at + 12 + ((u64{name} + 3) & ~u64{3});
		const u64 next = desc_at + ((u64{desc} + 3) & ~u64{3});
		if (next > end) {
			break;
		}
		if (type == kNoteAbi && name == 5 && __builtin_memcmp(&file[at + 12], "KaOS", 5) == 0) {
			if (found || desc != sizeof(AbiNote)) {
				return Error::NoNote;
			}
			out = load<AbiNote>(&file[desc_at]);
			found = true;
		}
		at = next;
	}
	return Error::Ok;
}

Error check_header(const Ehdr& h, Bytes file)
{
	constexpr u8 kIdent[7] = {0x7f, 'E', 'L', 'F', 2, 1, 1}; // 64-bit, little-endian, version 1
	if (__builtin_memcmp(h.ident, kIdent, sizeof kIdent) != 0 || h.machine != kEmRiscv) {
		return Error::NotElf;
	}
	if (h.type != kEtDyn) {
		return Error::NotDyn;
	}
	if ((h.flags & kEfFloatAbi) != kEfFloatDouble) {
		return Error::FloatAbi;
	}
	if (h.phentsize != sizeof(Phdr) || h.phnum == 0 || h.phnum > kPhdrsMax || h.phoff % 8 != 0 ||
	    !fits(h.phoff, sizeof(Phdr) * u64{h.phnum}, file.size() < kPage ? file.size() : kPage)) {
		return Error::BadHeaders;
	}
	return Error::Ok;
}

Error check_note(const AbiNote& note, bool found, const Limits& limits)
{
	if (!found || note.note_version != kNoteVersion) {
		return Error::NoNote;
	}
	if (note.abi_version >> 16 != limits.abi_version >> 16) {
		return Error::WrongAbi;
	}
	return (note.isa_need & ~limits.isa_have) != 0 ? Error::NeedsIsa : Error::Ok;
}

} // namespace

const char* error_name(Error e)
{
	constexpr const char* kNames[] = {
	    "Ok",         "NotElf",     "NotDyn",       "FloatAbi",       "BadHeaders", "BadSegment",
	    "WriteExec",  "SharedPage", "TooMany",      "NoNote",         "WrongAbi",   "NeedsIsa",
	    "BadTls",     "BadRelro",   "BadDynamic",   "ForbiddenEntry", "NoHash",     "BadSymbol",
	    "BadVersion", "BadReloc",   "UnknownReloc", "BadEntry",       "BadSection"};
	const auto i = static_cast<u32>(e);
	return i < sizeof(kNames) / sizeof(kNames[0]) ? kNames[i] : "?";
}

const Segment* Headers::find(u64 vaddr, u64 size) const
{
	for (u32 i = 0; i < count; i++) {
		const Segment& s = segments[i];
		if (vaddr >= s.vaddr && fits(vaddr - s.vaddr, size, s.memsz)) {
			return &s;
		}
	}
	return nullptr;
}

Error read_headers(Bytes file, u64 file_size, const Limits& limits, Headers& out)
{
	if (file.size() < sizeof(Ehdr) || file_size < file.size()) {
		return Error::NotElf;
	}
	const auto h = load<Ehdr>(file.data());
	if (const Error e = check_header(h, file); e != Error::Ok) {
		return e;
	}
	Headers r;
	r.entry = h.entry;
	bool found_note = false;
	for (u32 i = 0; i < h.phnum; i++) {
		const auto p = load<Phdr>(&file[h.phoff + sizeof(Phdr) * u64{i}]);
		switch (p.type) {
		case kPtLoad:
			if (p.memsz != 0) {
				if (const Error e = read_segment(p, file_size, r); e != Error::Ok) {
					return e;
				}
			}
			break;
		case kPtNote:
			if (const Error e = read_note(file, p, found_note, r.note); e != Error::Ok) {
				return e;
			}
			break;
		case kPtTls:
			if (r.has_tls || p.align > kTlsAlignMax || (p.align & (p.align - 1)) != 0 ||
			    p.filesz > p.memsz || p.memsz > kVaddrMax) {
				return Error::BadTls;
			}
			r.has_tls = true;
			r.tls = {p.vaddr, p.filesz};
			r.tls_memsz = p.memsz;
			r.tls_align = p.align == 0 ? 1 : p.align;
			break;
		case kPtDynamic:
			r.dynamic = {p.vaddr, p.filesz};
			break;
		case kPtRelro:
			r.relro = {p.vaddr, p.memsz};
			break;
		case kPtInterp:
			r.has_interp = true;
			break;
		default:
			break;
		}
	}
	if (const Error e = check_note(r.note, found_note, limits); e != Error::Ok) {
		return e;
	}
	// The headers themselves must be in memory: dl_iterate_phdr hands them out.
	for (u32 i = 0; i < r.count; i++) {
		const Segment& s = r.segments[i];
		if (s.offset == 0 && fits(h.phoff, sizeof(Phdr) * u64{h.phnum}, s.filesz)) {
			r.phdrs = {s.vaddr + h.phoff, sizeof(Phdr) * u64{h.phnum}};
		}
	}
	if (r.phdrs.size == 0) {
		return Error::BadHeaders;
	}
	if (r.has_tls && r.tls.size != 0 && r.find(r.tls.vaddr, r.tls.size) == nullptr) {
		return Error::BadTls;
	}
	if (r.relro.size != 0) {
		const Segment* s = r.find(r.relro.vaddr, 1);
		if (s == nullptr || !s->write || r.relro.vaddr % kPage != s->vaddr % kPage ||
		    !fits(r.relro.vaddr - s->first_page(), r.relro.size, s->end_page() - s->first_page())) {
			return Error::BadRelro;
		}
	}
	if (const Segment* s = r.find(r.entry, 2);
	    r.entry != 0 && (s == nullptr || !s->exec || r.entry % 2 != 0)) {
		return Error::BadEntry;
	}
	out = r;
	return Error::Ok;
}

Error section_table(Bytes file, u64 file_size, Part& table)
{
	table = {};
	if (file.size() < sizeof(Ehdr)) {
		return Error::NotElf;
	}
	const auto h = load<Ehdr>(file.data());
	if (h.shnum == 0) {
		return h.shoff == 0 ? Error::Ok : Error::BadSection; // 65280 and more are written elsewhere
	}
	if (h.shnum > kSectionsMax || h.shentsize != sizeof(Shdr) || h.shstrndx >= h.shnum ||
	    !fits(h.shoff, sizeof(Shdr) * u64{h.shnum}, file_size)) {
		return Error::BadSection;
	}
	table = {h.shoff, sizeof(Shdr) * u64{h.shnum}};
	return Error::Ok;
}

Error section_names(Bytes file, Bytes table, u64 file_size, Part& names)
{
	names = {};
	if (file.size() < sizeof(Ehdr)) {
		return Error::NotElf;
	}
	const u64 at = sizeof(Shdr) * u64{load<Ehdr>(file.data()).shstrndx};
	if (!fits(at, sizeof(Shdr), table.size())) {
		return Error::BadSection;
	}
	const auto s = load<Shdr>(&table[at]);
	if (s.type == kShtNobits || s.size > kSectionNamesMax || !fits(s.offset, s.size, file_size)) {
		return Error::BadSection;
	}
	names = {s.offset, s.size};
	return Error::Ok;
}

Error find_section(Bytes table, Bytes names, const char* name, u64 file_size, Part& out)
{
	const u64 length = __builtin_strlen(name) + 1; // with its NUL
	out = {};
	for (u64 at = 0; fits(at, sizeof(Shdr), table.size()); at += sizeof(Shdr)) {
		const auto s = load<Shdr>(&table[at]);
		if (!fits(s.name, length, names.size()) ||
		    __builtin_memcmp(&names[s.name], name, length) != 0) {
			continue;
		}
		if (s.type == kShtNobits || !fits(s.offset, s.size, file_size)) {
			return Error::BadSection;
		}
		out = {s.offset, s.size};
		return Error::Ok;
	}
	return Error::Ok;
}

const std::byte* View::at(u64 vaddr, u64 size) const
{
	const Segment* s = headers_->find(vaddr, size);
	if (s == nullptr || !fits(vaddr - s->vaddr, size, s->filesz)) {
		return nullptr;
	}
	if (parts_ != nullptr) {
		return parts_[s - headers_->segments] + (vaddr - s->vaddr);
	}
	return mapped_ ? base_ + vaddr : base_ + s->offset + (vaddr - s->vaddr);
}

u32 gnu_hash(const char* name)
{
	u32 h = 5381;
	for (; *name != 0; name++) {
		h = h * 33 + static_cast<u8>(*name);
	}
	return h;
}

bool same_name(const char* a, const char* b)
{
	while (*a != 0 && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

namespace {

// The dynamic table's values, as they come.
struct Raw {
	u64 strtab = 0, strsz = 0, symtab = 0, hash = 0, versym = 0;
	u64 rela = 0, relasz = 0, jmprel = 0, pltrelsz = 0, relr = 0, relrsz = 0;
	u64 soname = 0;
	bool has_soname = false;
};

Error read_entry(const Dyn& e, Raw& raw, Dynamic& d)
{
	switch (e.tag) {
	case kDtStrTab:
		raw.strtab = e.value;
		break;
	case kDtStrSz:
		raw.strsz = e.value;
		break;
	case kDtSymTab:
		raw.symtab = e.value;
		break;
	case kDtGnuHash:
		raw.hash = e.value;
		break;
	case kDtVerSym:
		raw.versym = e.value;
		break;
	case kDtRela:
		raw.rela = e.value;
		break;
	case kDtRelaSz:
		raw.relasz = e.value;
		break;
	case kDtJmpRel:
		raw.jmprel = e.value;
		break;
	case kDtPltRelSz:
		raw.pltrelsz = e.value;
		break;
	case kDtRelr:
		raw.relr = e.value;
		break;
	case kDtRelrSz:
		raw.relrsz = e.value;
		break;
	case kDtSoname:
		raw.soname = e.value;
		raw.has_soname = true;
		break;
	case kDtPreinitArray:
		d.preinit.vaddr = e.value;
		break;
	case kDtPreinitArraySz:
		d.preinit.size = e.value;
		break;
	case kDtInitArray:
		d.init.vaddr = e.value;
		break;
	case kDtInitArraySz:
		d.init.size = e.value;
		break;
	case kDtFiniArray:
		d.fini.vaddr = e.value;
		break;
	case kDtFiniArraySz:
		d.fini.size = e.value;
		break;
	case kDtVerNeed:
		d.verneed = e.value;
		break;
	case kDtVerNeedNum:
		d.verneed_count = static_cast<u32>(e.value);
		break;
	case kDtVerDef:
		d.verdef = e.value;
		break;
	case kDtVerDefNum:
		d.verdef_count = static_cast<u32>(e.value);
		break;
	case kDtRelaEnt:
		if (e.value != sizeof(Rela)) {
			return Error::BadDynamic;
		}
		break;
	case kDtSymEnt:
		if (e.value != sizeof(Sym)) {
			return Error::BadDynamic;
		}
		break;
	case kDtRelrEnt:
		if (e.value != 8) {
			return Error::BadDynamic;
		}
		break;
	case kDtPltRel:
		if (e.value != static_cast<u64>(kDtRela)) {
			return Error::ForbiddenEntry;
		}
		break;
	case kDtFlags:
		if ((e.value & (kDfSymbolic | kDfTextRel)) != 0) {
			return Error::ForbiddenEntry;
		}
		d.static_tls = (e.value & kDfStaticTls) != 0;
		break;
	case kDtTextRel:
	case kDtRel:
	case kDtInit:
	case kDtFini:
	case kDtRpath:
	case kDtRunpath:
	case kDtSymbolic:
		return Error::ForbiddenEntry;
	default:
		break;
	}
	return Error::Ok;
}

template <class T> bool take(const View& v, u64 vaddr, u64 bytes, const T*& table, u64& count)
{
	if (bytes == 0) {
		return true;
	}
	table = v.table<T>(vaddr, bytes / sizeof(T));
	count = bytes / sizeof(T);
	return bytes % sizeof(T) == 0 && table != nullptr;
}

// How many symbols there are: the format says it nowhere but in the longest hash chain.
Error read_hash(const View& v, u64 vaddr, Dynamic& d)
{
	const auto* head = v.table<u32>(vaddr, 4);
	if (vaddr == 0 || head == nullptr) {
		return Error::NoHash;
	}
	GnuHash& h = d.hash;
	h = {.bucket_count = head[0],
	     .first_symbol = head[1],
	     .bloom_count = head[2],
	     .bloom_shift = head[3]};
	const u64 bloom_at = vaddr + 16, buckets_at = bloom_at + u64{h.bloom_count} * 8,
	          chains_at = buckets_at + u64{h.bucket_count} * 4;
	h.bloom = v.table<u64>(bloom_at, h.bloom_count);
	h.buckets = v.table<u32>(buckets_at, h.bucket_count);
	if (h.bucket_count == 0 || h.bloom_count == 0 || (h.bloom_count & (h.bloom_count - 1)) != 0 ||
	    h.bloom_shift > 31 || h.bloom == nullptr || h.buckets == nullptr) {
		return Error::NoHash;
	}
	u32 last = 0;
	for (u32 i = 0; i < h.bucket_count; i++) {
		if (h.buckets[i] != 0 && h.buckets[i] < h.first_symbol) {
			return Error::NoHash;
		}
		last = h.buckets[i] > last ? h.buckets[i] : last;
	}
	d.symbol_count = h.first_symbol;
	if (last != 0) {
		for (;; last++) {
			const auto* chain = v.table<u32>(chains_at + u64{last - h.first_symbol} * 4);
			if (chain == nullptr) {
				return Error::NoHash;
			}
			if ((*chain & 1) != 0) {
				break;
			}
		}
		d.symbol_count = last + 1;
	}
	h.chains = v.table<u32>(chains_at, d.symbol_count - h.first_symbol);
	return h.chains == nullptr && d.symbol_count != h.first_symbol ? Error::NoHash : Error::Ok;
}

Error check_symbols(const View& v, const Dynamic& d)
{
	for (u32 i = 1; i < d.symbol_count; i++) {
		const Sym& s = d.symbols[i];
		if (s.name >= d.strings_size) {
			return Error::BadSymbol;
		}
		if (!s.defined() || s.shndx == kShnAbs) {
			continue;
		}
		if (s.type() == kSttTls) {
			if (s.value > v.headers().tls_memsz) {
				return Error::BadSymbol;
			}
		} else if (s.value > v.headers().end()) {
			return Error::BadSymbol;
		}
	}
	return Error::Ok;
}

bool good_array(const View& v, const Range& r)
{
	return r.size == 0 || (r.size % 8 == 0 && v.table<u64>(r.vaddr, r.size / 8) != nullptr);
}

} // namespace

const char* Dynamic::needed(u32 n) const
{
	for (u32 i = 0; i < table_count; i++) {
		if (table[i].tag == kDtNeeded && n-- == 0) {
			return string(table[i].value);
		}
	}
	return nullptr;
}

namespace {

Error check_versions(const View& v, const Dynamic& d);

} // namespace

Error read_dynamic(const View& v, Dynamic& out)
{
	const Range r = v.headers().dynamic;
	Dynamic d;
	u64 entries = 0;
	if (r.size == 0 || !take(v, r.vaddr, r.size, d.table, entries)) {
		return Error::BadDynamic;
	}
	Raw raw;
	while (d.table_count < entries && d.table[d.table_count].tag != kDtNull) {
		if (const Error e = read_entry(d.table[d.table_count], raw, d); e != Error::Ok) {
			return e;
		}
		d.table_count++;
	}
	d.strings = reinterpret_cast<const char*>(v.at(raw.strtab, raw.strsz));
	d.strings_size = raw.strsz;
	if (raw.strsz == 0 || d.strings == nullptr || d.strings[raw.strsz - 1] != 0) {
		return Error::BadDynamic;
	}
	if (const Error e = read_hash(v, raw.hash, d); e != Error::Ok) {
		return e;
	}
#ifndef KAOS_ELF_FLAW_NO_SYMTAB_BOUND
	d.symbols = v.table<Sym>(raw.symtab, d.symbol_count);
#else
	d.symbols = reinterpret_cast<const Sym*>(v.at(raw.symtab & ~u64{7}, 0));
#endif
	if (d.symbols == nullptr) {
		return Error::BadDynamic;
	}
	if (raw.versym != 0) {
		d.versions = v.table<u16>(raw.versym, d.symbol_count);
		if (d.versions == nullptr) {
			return Error::BadDynamic;
		}
	}
	if (!take(v, raw.rela, raw.relasz, d.rela, d.rela_count) ||
	    !take(v, raw.jmprel, raw.pltrelsz, d.plt, d.plt_count) ||
	    !take(v, raw.relr, raw.relrsz, d.relr, d.relr_count) || !good_array(v, d.preinit) ||
	    !good_array(v, d.init) || !good_array(v, d.fini)) {
		return Error::BadDynamic;
	}
	if (raw.has_soname) {
		d.soname = d.string(raw.soname);
		if (d.soname == nullptr) {
			return Error::BadDynamic;
		}
	}
	for (u32 i = 0; i < d.table_count; i++) {
		if (d.table[i].tag == kDtNeeded && d.string(d.table[i].value) == nullptr) {
			return Error::BadDynamic;
		}
	}
	if (const Error e = check_symbols(v, d); e != Error::Ok) {
		return e;
	}
	if (const Error e = check_versions(v, d); e != Error::Ok) {
		return e;
	}
	out = d;
	return Error::Ok;
}

namespace {

// Calls fn(index, Version) for each definition and need; it answers false to stop.
template <class Fn> Error walk_versions(const View& v, const Dynamic& d, Fn fn)
{
	u32 left = kVersionsMax;
	u64 at = d.verdef;
	for (u32 i = 0; i < d.verdef_count; i++) {
		if (left-- == 0) {
			return Error::BadVersion;
		}
		const auto* def = v.table<Verdef>(at);
		if (def == nullptr) {
			return Error::BadVersion;
		}
		const auto* aux = v.table<Verdaux>(at + def->aux);
		const char* name = aux == nullptr ? nullptr : d.string(aux->name);
		if (def->version != 1 || name == nullptr) {
			return Error::BadVersion;
		}
		if ((def->flags & kVerFlagBase) == 0 &&
		    !fn(def->index, Version{.name = name, .hash = def->hash})) {
			return Error::Ok;
		}
		if (def->next == 0) {
			break;
		}
		at += def->next;
	}
	at = d.verneed;
	for (u32 i = 0; i < d.verneed_count; i++) {
		const auto* need = v.table<Verneed>(at);
		const char* file = need == nullptr ? nullptr : d.string(need->file);
		if (file == nullptr || need->version != 1) {
			return Error::BadVersion;
		}
		u64 aux_at = at + need->aux;
		for (u32 k = 0; k < need->count; k++) {
			if (left-- == 0) {
				return Error::BadVersion;
			}
			const auto* aux = v.table<Vernaux>(aux_at);
			const char* name = aux == nullptr ? nullptr : d.string(aux->name);
			if (name == nullptr) {
				return Error::BadVersion;
			}
			if (!fn(aux->other, Version{.name = name,
			                            .file = file,
			                            .hash = aux->hash,
			                            .weak = (aux->flags & kVerFlagWeak) != 0})) {
				return Error::Ok;
			}
			if (aux->next == 0) {
				break;
			}
			aux_at += aux->next;
		}
		if (need->next == 0) {
			break;
		}
		at += need->next;
	}
	return Error::Ok;
}

Error check_versions(const View& v, const Dynamic& d)
{
	return walk_versions(v, d, [](u16, const Version&) { return true; });
}

} // namespace

std::optional<Version> version_of(const View& v, const Dynamic& d, u16 index)
{
	std::optional<Version> found;
	(void)walk_versions(v, d, [&](u16 i, const Version& version) {
		if (i == index) {
			found = version;
		}
		return i != index;
	});
	return found;
}

Error check_relocations(const View& v, const Dynamic& d)
{
	const Headers& h = v.headers();
	const Segment* last = nullptr; // relocations come in runs
	const auto writable = [&](u64 vaddr) {
		if (last == nullptr || vaddr < last->vaddr || !fits(vaddr - last->vaddr, 8, last->memsz)) {
			last = h.find(vaddr, 8);
		}
		return vaddr % 8 == 0 && last != nullptr && last->write;
	};
	const auto check = [&](const Rela* table, u64 count) {
		for (u64 i = 0; i < count; i++) {
			const Rela& r = table[i];
			switch (r.type()) {
			case 0:
				continue;
			case kR64:
			case kRRelative:
			case kRJumpSlot:
			case kRTlsDtpMod64:
			case kRTlsDtpRel64:
			case kRTlsTpRel64:
			case kRIRelative:
				break;
			default:
				return Error::UnknownReloc;
			}
			if (!writable(r.offset)) {
				return Error::BadReloc;
			}
			if (r.symbol() >= d.symbol_count && r.symbol() != 0) {
				return Error::BadSymbol;
			}
		}
		return Error::Ok;
	};
	if (const Error e = check(d.rela, d.rela_count); e != Error::Ok) {
		return e;
	}
	if (const Error e = check(d.plt, d.plt_count); e != Error::Ok) {
		return e;
	}
	u64 where = 0;
	bool started = false;
	for (u64 i = 0; i < d.relr_count; i++) {
		const u64 word = d.relr[i];
		if ((word & 1) == 0) {
			if (!writable(word)) {
				return Error::BadReloc;
			}
			where = word + 8;
			started = true;
			continue;
		}
		for (u64 bits = word >> 1, at = where; bits != 0; bits >>= 1, at += 8) {
			if (!started || ((bits & 1) != 0 && !writable(at))) {
				return Error::BadReloc;
			}
		}
		where += u64{63} * 8;
	}
	return Error::Ok;
}

const Sym* lookup(const View& v, const Dynamic& d, const char* name, u32 hash,
                  const Version* version)
{
	const GnuHash& g = d.hash;
	const u64 word = g.bloom[(hash / 64) & (g.bloom_count - 1)];
	if (((word >> (hash % 64)) & (word >> ((hash >> g.bloom_shift) % 64)) & 1) == 0) {
		return nullptr;
	}
	u32 i = g.buckets[hash % g.bucket_count];
	if (i == 0) {
		return nullptr;
	}
	for (;; i++) {
		const u32 chain = g.chains[i - g.first_symbol];
		const Sym& s = d.symbols[i];
		if ((chain | 1) == (hash | 1) && s.defined() && s.bind() != kStbLocal &&
		    s.visibility() != kStvHidden && s.visibility() != kStvInternal &&
		    same_name(d.strings + s.name, name)) {
			if (d.versions == nullptr) {
				return &s;
			}
			const u16 tag = d.versions[i];
			const auto index = static_cast<u16>(tag & kVerIndex);
			bool fits_version = (tag & kVerHidden) == 0;
			if (version != nullptr) {
				// With an index of 0 or 1 this one has no version, and fits any.
				const auto have = index > 1 ? version_of(v, d, index) : std::nullopt;
				fits_version = index <= 1 || (have && have->hash == version->hash &&
				                              same_name(have->name, version->name));
			}
			if (fits_version) {
				return &s;
			}
		}
		if ((chain & 1) != 0) {
			return nullptr;
		}
	}
}

} // namespace kaos::elf
