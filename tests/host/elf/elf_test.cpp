// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// elf.rules (LLD-10.5 §8): the library sample.S makes with the pinned LLD is accepted, and the same
// file with one thing changed is refused, for that reason, once for each rule of §4.5.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <kaos/elf/elf.hpp>
#include <kaos/ktest/ktest.hpp>
#include <string>
#include <vector>

using namespace kaos::elf;

namespace {

constexpr Limits kLimits{.abi_version = 0x10000, .isa_have = 7};

struct Image {
	std::vector<std::byte> bytes;

	Image()
	{
		std::ifstream f(KAOS_ELF_SAMPLE, std::ios::binary);
		const std::vector<char> v{std::istreambuf_iterator<char>(f), {}};
		bytes.resize(v.size());
		std::memcpy(bytes.data(), v.data(), v.size());
	}
	template <class T> T& at(u64 offset) { return *reinterpret_cast<T*>(&bytes.at(offset)); }
	Ehdr& header() { return at<Ehdr>(0); }
	// The n-th program header of a type.
	Phdr& segment(u32 type, u32 n = 0)
	{
		for (u32 i = 0;; i++) {
			auto& p = at<Phdr>(header().phoff + i * sizeof(Phdr));
			if (p.type == type && n-- == 0) {
				return p;
			}
		}
	}
	// In this image a read-only address is its offset; the first writable segment's is too.
	Dyn& entry(i64 tag)
	{
		auto* d = &at<Dyn>(segment(kPtDynamic).offset);
		while (d->tag != tag) {
			d++;
		}
		return *d;
	}
	// A note is aligned to 4 bytes, and AbiNote to 8.
	void change_note(void (*change)(AbiNote&))
	{
		std::byte* const at = &bytes.at(segment(kPtNote).offset + 20);
		AbiNote note{};
		std::memcpy(&note, at, sizeof note);
		change(note);
		std::memcpy(at, &note, sizeof note);
	}

	Error check()
	{
		Headers h;
		if (const Error e = read_headers(bytes, bytes.size(), kLimits, h); e != Error::Ok) {
			return e;
		}
		const View v = View::of_file(h, bytes);
		Dynamic d;
		if (const Error e = read_dynamic(v, d); e != Error::Ok) {
			return e;
		}
		return check_relocations(v, d);
	}
};

struct Rule {
	const char* what;
	Error want;
	std::function<void(Image&)> change;
};

// NOLINTNEXTLINE(bugprone-throwing-static-initialization): no memory, no test
const Rule kRules[] = {
    {"magic", Error::NotElf, [](Image& i) { i.header().ident[0] = 0; }},
    {"32-bit", Error::NotElf, [](Image& i) { i.header().ident[4] = 1; }},
    {"big-endian", Error::NotElf, [](Image& i) { i.header().ident[5] = 2; }},
    {"machine", Error::NotElf, [](Image& i) { i.header().machine = 62; }},
    {"ET_EXEC", Error::NotDyn, [](Image& i) { i.header().type = 2; }},
    {"soft float", Error::FloatAbi, [](Image& i) { i.header().flags &= ~kEfFloatAbi; }},
    {"program headers far away", Error::BadHeaders, [](Image& i) { i.header().phoff = 4096; }},
    {"33 program headers", Error::BadHeaders, [](Image& i) { i.header().phnum = 33; }},
    {"program headers unmapped", Error::BadHeaders,
	 [](Image& i) { i.segment(kPtLoad).filesz = i.segment(kPtLoad).memsz = 64; }},
    {"note absent", Error::NoNote, [](Image& i) { i.segment(kPtNote).type = 0; }},
    {"note's name", Error::NoNote,
	 [](Image& i) { i.at<char>(i.segment(kPtNote).offset + 12) = 'k'; }},
    {"note's size", Error::NoNote, [](Image& i) { i.at<u32>(i.segment(kPtNote).offset + 4) = 28; }},
    {"note's version", Error::NoNote,
	 [](Image& i) { i.change_note([](AbiNote& n) { n.note_version = 2; }); }},
    {"ABI 2", Error::WrongAbi,
	 [](Image& i) { i.change_note([](AbiNote& n) { n.abi_version = 0x20000; }); }},
    {"needs V", Error::NeedsIsa,
	 [](Image& i) { i.change_note([](AbiNote& n) { n.isa_need |= 8; }); }},
    {"write and execute", Error::WriteExec, [](Image& i) { i.segment(kPtLoad, 1).flags |= kPfW; }},
    {"execute only", Error::WriteExec, [](Image& i) { i.segment(kPtLoad, 1).flags = kPfX; }},
    {"offset and address disagree", Error::BadSegment,
	 [](Image& i) { i.segment(kPtLoad, 3).vaddr += 8; }},
    {"beyond the file", Error::BadSegment,
	 [](Image& i) { i.segment(kPtLoad, 3).filesz = i.segment(kPtLoad, 3).memsz = 1 << 20; }},
    {"larger in the file", Error::BadSegment, [](Image& i) { i.segment(kPtLoad, 3).filesz++; }},
    {"a length that wraps", Error::BadSegment,
	 [](Image& i) { i.segment(kPtLoad, 3).memsz = ~u64{0}; }},
    {"p_align of 4 MiB", Error::BadSegment, [](Image& i) { i.segment(kPtLoad).align = 4 << 20; }},
    {"zeros in read-only", Error::BadSegment, [](Image& i) { i.segment(kPtLoad).memsz++; }},
    {"out of order", Error::SharedPage,
	 [](Image& i) { std::swap(i.segment(kPtLoad, 2), i.segment(kPtLoad, 3)); }},
    {"one page of two segments", Error::SharedPage,
	 [](Image& i) { i.segment(kPtLoad, 3).vaddr -= 4096; }},
    {"text's page of the file mapped as data", Error::SharedPage,
	 [](Image& i) { i.segment(kPtLoad, 3).offset -= 4096; }},
    {"two PT_TLS", Error::BadTls, [](Image& i) { i.segment(kPtNote).type = kPtTls; }},
    {"TLS alignment", Error::BadTls, [](Image& i) { i.segment(kPtTls).align = 8192; }},
    {"TLS outside", Error::BadTls, [](Image& i) { i.segment(kPtTls).vaddr = 1 << 20; }},
    {"RELRO read-only", Error::BadRelro, [](Image& i) { i.segment(kPtRelro).vaddr = 0; }},
    {"RELRO too long", Error::BadRelro, [](Image& i) { i.segment(kPtRelro).memsz += 4096; }},
    {"entry in data", Error::BadEntry, [](Image& i) { i.header().entry = 0x100; }},
    {"no dynamic table", Error::BadDynamic, [](Image& i) { i.segment(kPtDynamic).type = 0; }},
    {"dynamic table outside", Error::BadDynamic,
	 [](Image& i) { i.segment(kPtDynamic).vaddr = 1 << 20; }},
    {"DT_TEXTREL", Error::ForbiddenEntry, [](Image& i) { i.entry(kDtSoname).tag = kDtTextRel; }},
    {"DF_TEXTREL", Error::ForbiddenEntry, [](Image& i) { i.entry(kDtFlags).value |= kDfTextRel; }},
    {"DF_SYMBOLIC", Error::ForbiddenEntry,
	 [](Image& i) { i.entry(kDtFlags).value |= kDfSymbolic; }},
    {"DT_SYMBOLIC", Error::ForbiddenEntry, [](Image& i) { i.entry(kDtSoname).tag = kDtSymbolic; }},
    {"DT_REL", Error::ForbiddenEntry, [](Image& i) { i.entry(kDtSoname).tag = kDtRel; }},
    {"DT_INIT", Error::ForbiddenEntry, [](Image& i) { i.entry(kDtSoname).tag = kDtInit; }},
    {"DT_FINI", Error::ForbiddenEntry, [](Image& i) { i.entry(kDtSoname).tag = kDtFini; }},
    {"DT_RPATH", Error::ForbiddenEntry, [](Image& i) { i.entry(kDtSoname).tag = kDtRpath; }},
    {"DT_RUNPATH", Error::ForbiddenEntry, [](Image& i) { i.entry(kDtSoname).tag = kDtRunpath; }},
    {"DT_PLTREL of REL", Error::ForbiddenEntry, [](Image& i) { i.entry(kDtPltRel).value = 17; }},
    {"no DT_GNU_HASH", Error::NoHash, [](Image& i) { i.entry(kDtGnuHash).tag = 0x70000000; }},
    {"no buckets", Error::NoHash, [](Image& i) { i.at<u32>(i.entry(kDtGnuHash).value) = 0; }},
    {"a bloom filter of 3 words", Error::NoHash,
	 [](Image& i) { i.at<u32>(i.entry(kDtGnuHash).value + 8) = 3; }},
    {"a chain without an end", Error::NoHash,
	 [](Image& i) {
	     const u64 hash = i.entry(kDtGnuHash).value;
	     i.at<u32>(hash + 16 + u64{i.at<u32>(hash + 8)} * 8) = 1 << 20;
     }},
    {"symbols outside", Error::BadDynamic, [](Image& i) { i.entry(kDtSymTab).value = 0x5c8; }},
    {"strings outside", Error::BadDynamic,
	 [](Image& i) { i.entry(kDtStrTab).value = u64{1} << 20; }},
    {"strings without an end", Error::BadDynamic, [](Image& i) { i.entry(kDtStrSz).value--; }},
    {"a needed name outside", Error::BadDynamic, [](Image& i) { i.entry(kDtNeeded).value = 4096; }},
    {"relocations outside", Error::BadDynamic,
	 [](Image& i) { i.entry(kDtRelaSz).value += 24 << 10; }},
    {"a part of a relocation", Error::BadDynamic, [](Image& i) { i.entry(kDtRelaSz).value -= 8; }},
    {"init array outside", Error::BadDynamic,
	 [](Image& i) { i.entry(kDtInitArray).value = u64{1} << 20; }},
    {"a symbol's name outside", Error::BadSymbol,
	 [](Image& i) { i.at<Sym>(i.entry(kDtSymTab).value + 24).name = 4096; }},
    {"a symbol's value outside", Error::BadSymbol,
	 [](Image& i) { i.at<Sym>(i.entry(kDtSymTab).value + u64{24} * 5).value = u64{1} << 20; }},
    {"a version's name outside", Error::BadVersion,
	 [](Image& i) { i.at<Verneed>(i.entry(kDtVerNeed).value).file = 4096; }},
    {"versions outside", Error::BadVersion,
	 [](Image& i) { i.entry(kDtVerDef).value = u64{1} << 20; }},
    {"R_RISCV_COPY", Error::UnknownReloc,
	 [](Image& i) { i.at<Rela>(i.entry(kDtRela).value).info = 4; }},
    {"a relocation in text", Error::BadReloc,
	 [](Image& i) { i.at<Rela>(i.entry(kDtRela).value).offset = 0x1000; }},
    {"an unaligned relocation", Error::BadReloc,
	 [](Image& i) { i.at<Rela>(i.entry(kDtRela).value).offset += 4; }},
    {"a relocation's symbol outside", Error::BadSymbol,
	 [](Image& i) { i.at<Rela>(i.entry(kDtRela).value).info |= u64{99} << 32; }},
    {"a RELR word in text", Error::BadReloc,
	 [](Image& i) { i.at<u64>(i.entry(kDtRelr).value) = 0x1000; }},
    {"a RELR bitmap first", Error::BadReloc,
	 [](Image& i) { i.at<u64>(i.entry(kDtRelr).value) = 3; }},
};

struct Open {
	Image image;
	Headers headers;
	View view;
	Dynamic dynamic;
	bool ok = false;

	Open()
	{
		ok = read_headers(image.bytes, image.bytes.size(), kLimits, headers) == Error::Ok;
		view = View::of_file(headers, image.bytes);
		ok = ok && read_dynamic(view, dynamic) == Error::Ok;
	}
	const Sym* find(const char* name, const Version* version = nullptr) const
	{
		return lookup(view, dynamic, name, gnu_hash(name), version);
	}
};

} // namespace

KTEST_CASE(elf, accepted)
{
	Image i;
	const Error e = i.check();
	CHECK(e == Error::Ok);
	if (e != Error::Ok) {
		std::fprintf(stderr, "refused: %s\n", error_name(e));
	}
}

KTEST_CASE(elf, rules)
{
	for (const Rule& r : kRules) {
		Image i;
		r.change(i);
		const Error got = i.check();
		CHECK(got == r.want);
		if (got != r.want) {
			std::fprintf(stderr, "%s: %s, want %s\n", r.what, error_name(got), error_name(r.want));
		}
	}
}

KTEST_CASE(elf, tables)
{
	const Open o;
	REQUIRE(o.ok);
	CHECK(o.headers.count == 4 && o.headers.has_tls && o.headers.tls_align == 64);
	CHECK(o.headers.tls.size == 8 && o.headers.tls_memsz >= 108);
	CHECK(o.headers.note.flags == kNoteAddon);
	CHECK(std::string(o.dynamic.soname) == "libsample.so.1");
	CHECK(std::string(o.dynamic.needed(0)) == "libother.so.1");
	CHECK(o.dynamic.needed(1) == nullptr);
	CHECK(o.dynamic.static_tls);
	CHECK(o.dynamic.init.size == 8 && o.dynamic.fini.size == 8);
	CHECK(o.dynamic.relr_count != 0 && o.dynamic.plt_count == 1);
}

KTEST_CASE(elf, lookups)
{
	const Open o;
	REQUIRE(o.ok);
	const auto first = version_of(o.view, o.dynamic, 2), second = version_of(o.view, o.dynamic, 3);
	REQUIRE(first.has_value() && second.has_value());
	const Version one{.name = "ONE", .hash = first ? first->hash : 0};
	const Version two{.name = "TWO", .hash = second ? second->hash : 0};
	const Version three{.name = "THREE", .hash = 1};
	const Sym* const old_answer = o.find("answer", &one);
	const Sym* const new_answer = o.find("answer", &two);
	REQUIRE(old_answer != nullptr && new_answer != nullptr);
	CHECK(old_answer->value != new_answer->value);
	CHECK(o.find("answer") == new_answer); // the default version
	CHECK(o.find("answer", &three) == nullptr);
	CHECK(o.find("pick") != nullptr && o.find("pick")->type() == kSttGnuIfunc);
	CHECK(o.find("counter") != nullptr && o.find("counter")->type() == kSttTls);
	CHECK(o.find("outside") == nullptr); // undefined here
	CHECK(o.find("answers") == nullptr);
	const auto need = version_of(o.view, o.dynamic, o.dynamic.versions[1] & kVerIndex);
	CHECK(need && need->file != nullptr && std::string(need->file) == "libother.so.1");
}
