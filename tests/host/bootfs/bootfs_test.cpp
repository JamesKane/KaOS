// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-01.7 §8's host tests: the hashes against the reference implementations' values, images
// built and read back, the same bytes from the same inputs, and one image per error.
#include "vectors.hpp"
#include "writer.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <kaos/bootfs/blake3.hpp>
#include <kaos/bootfs/elf.hpp>
#include <kaos/ktest/ktest.hpp>
#include <unistd.h>

using namespace kaos::bootfs;

namespace {

std::vector<u8> pattern(std::size_t n)
{
	std::vector<u8> v(n);
	for (std::size_t i = 0; i < n; i++) {
		v[i] = u8(i % 251);
	}
	return v;
}

std::string hex(std::span<const u8> b)
{
	std::string s;
	for (const u8 x : b) {
		s += "0123456789abcdef"[x >> 4];
		s += "0123456789abcdef"[x & 15];
	}
	return s;
}

// ---- A program ----

struct Ph {
	u32 type, flags;
	u64 offset, vaddr, filesz, memsz;
};
constexpr Ph kText{
    .type = 1, .flags = 5, .offset = 0, .vaddr = 0x100000, .filesz = 0x1100, .memsz = 0x1100};
constexpr Ph kData{
    .type = 1, .flags = 6, .offset = 0x1100, .vaddr = 0x103100, .filesz = 0x80, .memsz = 0x5000};

struct ElfSpec {
	std::vector<Ph> ph{kText, kData};
	u64 entry = 0x100200;
	u64 phoff = 64;
	u16 type = 2;
	u16 machine = 243;
	u8 klass = 2;
};

std::vector<u8> elf(const ElfSpec& s)
{
	std::vector<u8> f(0x1200, 0x13);
	const auto put = [&](std::size_t at, u64 v, u32 n) {
		if (at < f.size() && n <= f.size() - at) {
			std::memcpy(f.data() + at, &v, n);
		}
	};
	std::memset(f.data(), 0, 64);
	put(0, 0x464c457f, 4);
	put(4, s.klass, 1);
	put(5, 1, 1);
	put(6, 1, 1);
	put(16, s.type, 2);
	put(18, s.machine, 2);
	put(24, s.entry, 8);
	put(32, s.phoff, 8);
	put(54, 56, 2);
	put(56, s.ph.size(), 2);
	for (std::size_t i = 0; i < s.ph.size(); i++) {
		const Ph& p = s.ph[i];
		const std::size_t at = s.phoff + 56 * i;
		put(at, p.type, 4);
		put(at + 4, p.flags, 4);
		put(at + 8, p.offset, 8);
		put(at + 16, p.vaddr, 8);
		put(at + 24, p.vaddr, 8);
		put(at + 32, p.filesz, 8);
		put(at + 40, p.memsz, 8);
		put(at + 48, 4096, 8);
	}
	return f;
}

// ---- A directory of sources ----

class Tree
{
  public:
	Tree()
	{
		std::string t = (std::filesystem::temp_directory_path() / "bootfs-XXXXXX").string();
		if (::mkdtemp(t.data()) != nullptr) {
			path_ = t;
		}
	}
	~Tree()
	{
		try {
			if (!path_.empty()) {
				std::filesystem::remove_all(path_);
			}
		} catch (const std::exception& e) {
			std::fprintf(stderr, "%s\n", e.what());
		}
	}
	Tree(const Tree&) = delete;
	Tree& operator=(const Tree&) = delete;
	Tree(Tree&&) = delete;
	Tree& operator=(Tree&&) = delete;

	void file(const std::string& name, std::span<const u8> data) const
	{
		std::ofstream f(path_ + "/" + name, std::ios::binary);
		f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
	}
	const std::string& path() const { return path_; }

  private:
	std::string path_;
};

std::string name_of(const Bootfs& b, u32 i)
{
	return {b.name(i).data(), b.name(i).size()};
}

constexpr const char* kManifest = "# a comment\n"
                                  "file system/init  prog  exec init sig=application/x-init\n"
                                  "file a.conf  text   config type=text/plain  # another\n"
                                  "file system/empty none\n"
                                  "attr system/init KAOS:BOOT_ORDER LONG -7\n"
                                  "attr system/init BIG LLNG 1234567890123\n"
                                  "attr a.conf note CSTR two  words\n"
                                  "attr a.conf raw RAWT 00ff10\n";

std::vector<u8> good_image()
{
	Tree t;
	t.file("prog", elf({}));
	t.file("text", pattern(5000));
	t.file("none", {});
	Built b;
	const std::string e = build(kManifest, t.path(), b);
	if (!e.empty()) {
		std::fprintf(stderr, "good_image: %s\n", e.c_str());
	}
	return b.image;
}

void fix_checksum(std::vector<u8>& image)
{
	Header h;
	std::memcpy(&h, image.data(), sizeof h);
	h.meta_checksum = meta_checksum(Bytes(image).first(h.data_offset));
	std::memcpy(image.data(), &h, sizeof h);
}

} // namespace

KTEST_CASE(hash, xxh64_vectors)
{
	const std::vector<u8> all = pattern(1 << 20);
	for (const auto& v : kaos::test::kXxh64Vectors) {
		const Bytes d = Bytes(all).first(v.size);
		CHECK(xxh64(d, 0) == v.seed0);
		CHECK(xxh64(d, 1) == v.seed1);
		for (const std::size_t step : {1u, 7u, 32u, 45u}) { // in pieces
			if (v.size > 1000 && step < 32) {
				continue;
			}
			Xxh64 x(1);
			for (std::size_t i = 0; i < d.size(); i += step) {
				x.update(d.subspan(i, std::min(step, d.size() - i)));
			}
			CHECK(x.digest() == v.seed1);
		}
	}
}

KTEST_CASE(hash, blake3_vectors)
{
	const std::vector<u8> all = pattern(102400);
	for (const auto& v : kaos::test::kBlake3Vectors) {
		Blake3 b;
		b.update(Bytes(all).first(v.size));
		u8 out[Blake3::kOut];
		b.finish(out);
		CHECK(hex(out) == v.hex);
	}
}

KTEST_CASE(hash, blake3_keyed)
{
	const std::vector<u8> all = pattern(102400);
	u8 key[Blake3::kOut];
	std::memcpy(key, kaos::test::kBlake3Key, sizeof key);
	for (const auto& v : kaos::test::kBlake3Keyed) {
		Blake3 b(key);
		b.update(Bytes(all).first(v.size));
		u8 out[Blake3::kOut];
		b.finish(out);
		CHECK(hex(out) == v.hex);
	}
}

KTEST_CASE(image, read_back)
{
	const std::vector<u8> image = good_image();
	Bootfs b;
	REQUIRE(Bootfs::open(image, b) == BootfsError::Ok);
	REQUIRE(b.count() == 3);
	CHECK(name_of(b, 0) == "a.conf");
	CHECK(name_of(b, 1) == "system/empty");
	CHECK(name_of(b, 2) == "system/init");
	const auto init = b.find("system/init");
	const auto conf = b.find("a.conf");
	REQUIRE(init && conf);
	CHECK(!b.find("system"));
	CHECK(!b.find("zz"));
	CHECK(b.entry(*init).flags == (KAOS_BOOTFS_EXEC | KAOS_BOOTFS_INIT));
	CHECK(b.entry(*init).data_offset == b.header().data_offset); // manifest order, not name order
	CHECK(b.entry(*conf).flags == KAOS_BOOTFS_CONFIG);
	CHECK(std::ranges::equal(b.data(*conf), pattern(5000)));
	CHECK(b.data(1).empty());
	const auto order = b.attr(*init, "KAOS:BOOT_ORDER");
	REQUIRE(order && order->type == KAOS_BOOTFS_TYPE_INT32 && order->value.size() == 4);
	std::int32_t v = 0;
	std::memcpy(&v, order->value.data(), 4);
	CHECK(v == -7);
	const auto note = b.attr(*conf, "note");
	REQUIRE(note);
	CHECK(kstd::StrView(reinterpret_cast<const char*>(note->value.data()), note->value.size()) ==
	      "two  words");
	const auto raw = b.attr(*conf, "raw");
	REQUIRE(raw && raw->value.size() == 3);
	CHECK(raw->value[1] == 0xff);
	CHECK(b.attr(*init, "BEOS:APP_SIG").has_value());
	CHECK(!b.attr(*init, "BEOS:TYPE").has_value());

	Entry e;
	REQUIRE(init_file(image, b.header(), e) == BootfsError::Ok);
	CHECK(e.data_offset == b.entry(*init).data_offset);
	LoadPlan plan;
	REQUIRE(load_plan(Bytes(image).subspan(e.data_offset, e.size), plan) == ElfError::Ok);
	CHECK(plan.count == 2 && plan.entry == 0x100200);
	CHECK(plan.segments[0].exec && !plan.segments[0].write);
	CHECK(plan.segments[1].write && plan.segments[1].mem_size == 0x5000);
}

KTEST_CASE(image, many_files)
{
	for (const u32 n : {1u, 2u, 500u}) {
		Writer w;
		std::vector<std::vector<u8>> data(n);
		for (u32 i = 0; i < n; i++) {
			data[i] = pattern(i * 37 % 9000);
			const std::string path = "d" + std::to_string(i % 7) + "/f" + std::to_string(i);
			REQUIRE(w.add_file(path, data[i], 0).empty());
			REQUIRE(w.add_attr(path, "n", KAOS_BOOTFS_TYPE_RAW, pattern(i % 300)).empty());
			REQUIRE(w.add_attr(path, "a", KAOS_BOOTFS_TYPE_STRING, {'x'}).empty());
		}
		std::vector<u8> image;
		REQUIRE(w.write("", image).empty());
		CHECK(verify(image).empty());
		Bootfs b;
		REQUIRE(Bootfs::open(image, b) == BootfsError::Ok);
		CHECK(b.count() == n);
		for (u32 i = 0; i < n; i++) {
			const std::string path = "d" + std::to_string(i % 7) + "/f" + std::to_string(i);
			const auto at = b.find({path.data(), path.size()});
			REQUIRE(at);
			CHECK(std::ranges::equal(b.data(*at), data[i]));
			const auto a = b.attr(*at, "n");
			REQUIRE(a);
			CHECK(std::ranges::equal(a->value, pattern(i % 300)));
		}
		Entry e;
		CHECK(init_file(image, b.header(), e) == BootfsError::NoInit);
	}
}

KTEST_CASE(reproducible, same_bytes)
{
	Tree t;
	t.file("prog", elf({}));
	t.file("text", pattern(5000));
	t.file("none", {});
	Built a;
	Built b;
	Built spaced;
	REQUIRE(build(kManifest, t.path(), a).empty());
	Tree u; // another directory, files made in another order
	u.file("none", {});
	u.file("text", pattern(5000));
	u.file("prog", elf({}));
	REQUIRE(build(kManifest, u.path(), b).empty());
	CHECK(a.image == b.image);
	std::string m = kManifest;
	m.insert(m.find("a.conf  text"), "   ");
	m.insert(0, "\n# more\n\n");
	REQUIRE(build(m, t.path(), spaced).empty());
	CHECK(a.image == spaced.image);
}

KTEST_CASE(refused, manifest_errors)
{
	Tree t;
	ElfSpec skewed;
	skewed.ph[0].vaddr += 8;
	t.file("prog", elf({}));
	t.file("skewed", elf(skewed));
	t.file("text", pattern(10));
	struct Case {
		const char* manifest;
		const char* why;
	};
	constexpr Case kCases[] = {
	    {.manifest = "", .why = "no file"},
	    {.manifest = "fiel a text", .why = "line 1: unknown directive fiel"},
	    {.manifest = "\nfile a", .why = "line 2: file <path>"},
	    {.manifest = "file a text blue", .why = "unknown option blue"},
	    {.manifest = "file /a text", .why = "not a valid path"},
	    {.manifest = "file a//b text", .why = "not a valid path"},
	    {.manifest = "file a/../b text", .why = "not a valid path"},
	    {.manifest = "file a text\nfile a text", .why = "line 2: path already used"},
	    {.manifest = "file a text\nfile a/b text", .why = "a file and a directory"},
	    {.manifest = "file a/b text\nfile a text", .why = "a file and a directory"},
	    {.manifest = "file a missing", .why = "cannot read"},
	    {.manifest = "file a text exec", .why = "not mappable"},
	    {.manifest = "file a skewed exec", .why = "not mappable"},
	    {.manifest = "file a prog init", .why = "init needs exec"},
	    {.manifest = "file a prog exec init\nfile b prog exec init", .why = "a second init"},
	    {.manifest = "attr a x LONG 1", .why = "not added yet"},
	    {.manifest = "file a text\nattr a x LONG 1\nattr a x LONG 2", .why = "already set"},
	    {.manifest = "file a text\nattr a x LONG 3000000000", .why = "not a value"},
	    {.manifest = "file a text\nattr a x RAWT 0g", .why = "not a value"},
	    {.manifest = "file a text\nattr a x WORD 1", .why = "unknown attribute type"},
	    {.manifest = "file a text\ncorrupt 99999999", .why = "outside the image"},
	};
	for (const Case& c : kCases) {
		Built b;
		const std::string e = build(c.manifest, t.path(), b);
		if (e.find(c.why) == std::string::npos) {
			std::fprintf(stderr, "'%s': '%s', want '%s'\n", c.manifest, e.c_str(), c.why);
		}
		CHECK(e.find(c.why) != std::string::npos);
	}
}

// The first program must be one the kernel takes (§4.9): its loader's rules, one by one.
KTEST_CASE(refused, first_program)
{
	struct Case {
		ElfError want;
		std::function<void(ElfSpec&)> change;
	};
	const Case cases[] = {
	    {.want = ElfError::Ok, .change = [](ElfSpec&) {}},
	    {.want = ElfError::NotElf, .change = [](ElfSpec& s) { s.klass = 1; }},
	    {.want = ElfError::NotElf, .change = [](ElfSpec& s) { s.machine = 62; }},
	    {.want = ElfError::NotStatic, .change = [](ElfSpec& s) { s.type = 3; }},
	    {.want = ElfError::NotStatic, .change = [](ElfSpec& s) { s.ph[0].type = 3; }},
	    {.want = ElfError::BadHeaders, .change = [](ElfSpec& s) { s.phoff = 4090; }},
	    {.want = ElfError::BadHeaders, .change = [](ElfSpec& s) { s.phoff = 1ull << 40; }},
	    {.want = ElfError::BadHeaders, .change = [](ElfSpec& s) { s.ph.clear(); }},
	    {.want = ElfError::BadHeaders, .change = [](ElfSpec& s) { s.ph.resize(33); }},
	    {.want = ElfError::BadSegment, .change = [](ElfSpec& s) { s.ph[1].vaddr += 8; }},
	    {.want = ElfError::BadSegment, .change = [](ElfSpec& s) { s.ph[1].offset = 0x9100; }},
	    {.want = ElfError::BadSegment, .change = [](ElfSpec& s) { s.ph[1].filesz = 0x200; }},
	    {.want = ElfError::BadSegment, .change = [](ElfSpec& s) { s.ph[1].memsz = 0x7f; }},
	    {.want = ElfError::BadSegment, .change = [](ElfSpec& s) { s.ph[0].memsz += 1; }},
	    {.want = ElfError::BadSegment, .change = [](ElfSpec& s) { s.ph[0].vaddr = 0xf000; }},
	    {.want = ElfError::BadSegment, .change = [](ElfSpec& s) { s.ph[1].memsz = kUserTop; }},
	    {.want = ElfError::BadSegment, .change = [](ElfSpec& s) { s.ph[1].vaddr += kUserTop; }},
	    {.want = ElfError::WriteExec, .change = [](ElfSpec& s) { s.ph[1].flags = 7; }},
	    {.want = ElfError::Overlap, .change = [](ElfSpec& s) { s.ph[1].vaddr = 0x101100; }},
	    {.want = ElfError::Overlap, .change = [](ElfSpec& s) { std::swap(s.ph[0], s.ph[1]); }},
	    {.want = ElfError::BadEntry, .change = [](ElfSpec& s) { s.entry = 0x103100; }},
	    {.want = ElfError::BadEntry, .change = [](ElfSpec& s) { s.entry = 0x100201; }},
	    {.want = ElfError::TooMany,
		 .change =
		     [](ElfSpec& s) {
		         for (u32 i = 0; i < 8; i++) {
			         Ph p = kData;
			         p.vaddr = 0x200100 + u64{i} * 0x10000;
			         s.ph.push_back(p);
		         }
	         }},
	};
	for (const Case& c : cases) {
		ElfSpec s;
		c.change(s);
		LoadPlan plan;
		const ElfError got = load_plan(elf(s), plan);
		if (got != c.want) {
			std::fprintf(stderr, "case %td: %s, want %s\n", &c - cases, error_name(got),
			             error_name(c.want));
		}
		CHECK(got == c.want);
	}
	LoadPlan plan;
	CHECK(load_plan(Bytes(elf({})).first(63), plan) == ElfError::NotElf);
}

// One damaged image per rule of §3.2 to §3.4. The checksum is made good again after the damage
// unless the case is about the header's early checks.
KTEST_CASE(refused, damaged_images)
{
	const std::vector<u8> good = good_image();
	struct Case {
		BootfsError want;
		std::function<void(Header&, std::span<Entry>, std::span<Attr>, u8*)> change;
	};
	using H = Header&;
	using E = std::span<Entry>;
	using A = std::span<Attr>;
	using enum BootfsError;
	const Case cases[] = {
	    {.want = Ok, .change = [](H, E, A, u8*) {}},
	    {.want = BadMagic, .change = [](H h, E, A, u8*) { h.magic++; }},
	    {.want = BadVersion, .change = [](H h, E, A, u8*) { h.version = 2; }},
	    {.want = BadHeaderSize, .change = [](H h, E, A, u8*) { h.header_size = 64; }},
	    {.want = BadPageSize, .change = [](H h, E, A, u8*) { h.page_size = 16384; }},
	    {.want = BadFlags, .change = [](H h, E, A, u8*) { h.flags = 1; }},
	    {.want = ReservedNonZero, .change = [](H h, E, A, u8*) { h.reserved[23] = 1; }},
	    {.want = BadCounts, .change = [](H h, E, A, u8*) { h.entry_count = 0; }},
	    {.want = BadCounts, .change = [](H h, E, A, u8*) { h.entry_count = 16385; }},
	    {.want = BadCounts, .change = [](H h, E, A, u8*) { h.attr_count = 65537; }},
	    {.want = BadLayout, .change = [](H h, E, A, u8*) { h.dir_offset += 64; }},
	    {.want = BadLayout, .change = [](H h, E, A, u8*) { h.attr_offset -= 32; }},
	    {.want = BadLayout, .change = [](H h, E, A, u8*) { h.blob_offset++; }},
	    {.want = BadLayout, .change = [](H h, E, A, u8*) { h.blob_size = ~u64{0}; }},
	    {.want = BadLayout, .change = [](H h, E, A, u8*) { h.blob_size += 4096; }},
	    {.want = BadLayout, .change = [](H h, E, A, u8*) { h.total_size += 1; }},
	    {.want = BadLayout, .change = [](H h, E, A, u8*) { h.total_size = 0; }},
	    {.want = BadLayout, .change = [](H h, E, A, u8*) { h.total_size = 1ull << 31; }},
	    {.want = Truncated, .change = [](H h, E, A, u8*) { h.total_size += 4096; }},
	    {.want = ReservedNonZero, .change = [](H, E e, A, u8*) { e[1].reserved = 1; }},
	    {.want = BadEntry, .change = [](H, E e, A, u8*) { e[0].flags = 8; }},
	    {.want = BadEntry, .change = [](H, E e, A, u8*) { e[2].flags = KAOS_BOOTFS_INIT; }},
	    {.want = BadEntry, .change = [](H, E e, A, u8*) { e[0].flags = e[2].flags; }},
	    {.want = BadEntry, .change = [](H, E e, A, u8*) { e[0].data_offset += 8; }},
	    {.want = BadEntry, .change = [](H, E e, A, u8*) { e[0].data_offset = 0; }},
	    {.want = BadEntry, .change = [](H, E e, A, u8*) { e[0].data_offset = 1ull << 40; }},
	    {.want = BadEntry, .change = [](H, E e, A, u8*) { e[0].size = ~u64{0}; }},
	    {.want = BadName, .change = [](H, E e, A, u8*) { e[0].name_len = 0; }},
	    {.want = BadName, .change = [](H, E e, A, u8*) { e[0].name_offset = ~0u; }},
	    {.want = BadName, .change = [](H, E, A, u8* b) { b[0] = '/'; }},
	    {.want = BadName, .change = [](H, E, A, u8* b) { b[0] = 0xC0; }}, // not UTF-8
	    {.want = Unsorted, .change = [](H, E, A, u8* b) { b[0] = 'z'; }},
	    {.want = Duplicate,
		 .change =
		     [](H, E e, A, u8*) {
		         e[1].name_offset = e[2].name_offset;
		         e[1].name_len = e[2].name_len;
	         }},
	    {.want = BadAttr, .change = [](H, E e, A, u8*) { e[0].attr_first = 1; }},
	    {.want = BadAttr, .change = [](H, E e, A, u8*) { e[2].attr_count--; }},
	    {.want = BadAttr, .change = [](H, E e, A, u8*) { e[2].attr_count++; }},
	    {.want = ReservedNonZero, .change = [](H, E, A a, u8*) { a[0].reserved = 1; }},
	    {.want = ReservedNonZero, .change = [](H, E, A a, u8*) { a[0].reserved2 = 1; }},
	    {.want = BadAttr, .change = [](H, E, A a, u8*) { a[0].name_len = 0; }},
	    {.want = BadAttr, .change = [](H, E, A a, u8*) { a[0].name_offset = ~0u; }},
	    {.want = BadAttr, .change = [](H, E, A a, u8*) { a[0].value_offset = ~u64{0}; }},
	    {.want = BadAttr, .change = [](H, E, A a, u8*) { a[0].value_size = 65537; }},
	    {.want = BadAttr, .change = [](H, E, A a, u8*) { a[0].type = 'x'; }},
	    {.want = BadAttr, .change = [](H, E, A a, u8*) { a[0].type = KAOS_BOOTFS_TYPE_INT32; }},
	    {.want = BadAttr, .change = [](H, E, A a, u8*) { a[0].type = KAOS_BOOTFS_TYPE_INT64; }},
	    {.want = Unsorted, .change = [](H, E, A a, u8*) { std::swap(a[0], a[1]); }},
	    {.want = Duplicate, .change = [](H, E, A a, u8*) { a[1] = a[0]; }},
	    {.want = Overlap, .change = [](H, E e, A, u8*) { e[0].data_offset = e[2].data_offset; }},
	    {.want = Overlap, .change = [](H, E e, A, u8*) { e[0].size = 1; }},
	    {.want = Overlap,
		 .change =
		     [](H, E e, A, u8*) {
		         std::swap(e[0].data_offset, e[2].data_offset);
		         e[0].data_offset += 4096;
	         }},
	};
	for (const Case& c : cases) {
		std::vector<u8> image = good;
		Header h;
		std::memcpy(&h, image.data(), sizeof h);
		const Header was = h;
		std::vector<Entry> e(h.entry_count);
		std::vector<Attr> a(h.attr_count);
		std::memcpy(e.data(), image.data() + was.dir_offset, e.size() * sizeof(Entry));
		std::memcpy(a.data(), image.data() + was.attr_offset, a.size() * sizeof(Attr));
		c.change(h, e, a, image.data() + was.blob_offset);
		std::memcpy(image.data() + was.dir_offset, e.data(), e.size() * sizeof(Entry));
		std::memcpy(image.data() + was.attr_offset, a.data(), a.size() * sizeof(Attr));
		std::memcpy(image.data(), &h, sizeof h);
		h.meta_checksum = meta_checksum(Bytes(image).first(was.data_offset));
		std::memcpy(image.data(), &h, sizeof h);
		Bootfs b;
		const BootfsError got = Bootfs::open(image, b);
		if (got != c.want) {
			std::fprintf(stderr, "case %td: %s, want %s\n", &c - cases, error_name(got),
			             error_name(c.want));
		}
		CHECK(got == c.want);
	}

	Bootfs b;
	std::vector<u8> bad = good;
	bad[200] ^= 1;
	CHECK(Bootfs::open(bad, b) == BadChecksum);
	CHECK(Bootfs::open(Bytes(good).first(100), b) == Truncated);
	CHECK(Bootfs::open(Bytes(good).first(4000), b) == Truncated);
	REQUIRE(Bootfs::open(good, b) == Ok);
	bad = good;
	bad[b.entry(0).data_offset + 5] ^= 1;
	REQUIRE(Bootfs::open(bad, b) == Ok); // file contents are not under the checksum
	CHECK(!b.digest_ok(0) && b.digest_ok(2));
	CHECK(verify(bad).starts_with("BadDigest: a.conf"));
	bad = good;
	bad[b.header().data_offset - 1] = 1;
	fix_checksum(bad);
	CHECK(verify(bad) == "a gap is not zero");
}
