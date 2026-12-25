// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The loader without a kernel (LLD-03.3 §8): an image out of a file that changes or lies while it
// is read, and the cache with its two keys, its shares and what leaves it.
#include "../../../system/servers/loader/cache.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <kaos/bootfs/blake3.hpp>
#include <kaos/ktest/ktest.hpp>
#include <kaos/loader/protocol.h>
#include <vector>

using namespace kaos;
using namespace kaos::loader;

namespace {

constexpr elf::Limits kLimits{.abi_version = 0x10000, .isa_have = 7};
constexpr int32_t kShorter = -5;

std::vector<std::byte> read_file(const char* path)
{
	std::ifstream f(path, std::ios::binary);
	const std::vector<char> v{std::istreambuf_iterator<char>(f), {}};
	std::vector<std::byte> bytes(v.size());
	std::memcpy(bytes.data(), v.data(), v.size());
	return bytes;
}

std::vector<std::byte> sample()
{
	return read_file(KAOS_ELF_SAMPLE);
}
Hash digest_of(const std::vector<std::byte>& bytes)
{
	uint8_t sum[32];
	bootfs::Blake3 h;
	h.update({reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()});
	h.finish(sum);
	Hash all{};
	std::copy_n(sum, sizeof sum, all.begin());
	return all;
}

struct TestFile final : Source {
	std::vector<std::byte> bytes = sample();
	uint64_t now = 1;
	uint32_t reads = 0;
	std::function<void(TestFile&, uint32_t)> before_read; // with the number of the read
	std::function<void(uint32_t, uint64_t, std::span<std::byte>)> after_read;

	int32_t read(uint64_t offset, std::span<std::byte> to) override
	{
		reads++;
		if (before_read) {
			before_read(*this, reads);
		}
		if (offset > bytes.size() || to.size() > bytes.size() - offset) {
			return kShorter;
		}
		std::memcpy(to.data(), &bytes[offset], to.size());
		if (after_read) {
			after_read(reads, offset, to);
		}
		return 0;
	}
	int32_t version(uint64_t& v, uint64_t& size) override
	{
		v = now;
		size = bytes.size();
		return 0;
	}
};

struct TestRooms final : Rooms {
	int rooms = 0;
	uint64_t most = ~uint64_t{0};
	bool make(bool /*code*/, uint64_t pages, Room& out) override
	{
		if (pages > most) {
			return false;
		}
		out = {.memory = 1, .at = new std::byte[pages * 4096]{}, .pages = pages};
		rooms++;
		return true;
	}
	void drop(Room& room) override
	{
		rooms -= room.at != nullptr ? 1 : 0;
		delete[] room.at;
		room = {};
	}
};

// Where a segment's byte is in what was made.
const std::byte* place(const FileImage& m, const kaos_image_segment& s)
{
	return (s.memory == 0 ? m.text : m.data).at + uint64_t{s.page} * 4096 + s.vaddr % 4096;
}
bool holds(const FileImage& m, const std::vector<std::byte>& file)
{
	elf::Headers h;
	if (elf::read_headers(file, file.size(), kLimits, h) != elf::Error::Ok ||
	    h.count != m.image.segment_count) {
		return false;
	}
	for (uint32_t i = 0; i < h.count; i++) {
		const elf::Segment& s = h.segments[i];
		if (m.image.segments[i].vaddr != s.vaddr || m.image.segments[i].filesz != s.filesz ||
		    std::memcmp(place(m, m.image.segments[i]), &file[s.offset], s.filesz) != 0) {
			return false;
		}
	}
	return true;
}
// An offset in the file that lies in an executable segment (or in one that is not).
uint64_t byte_in(const std::vector<std::byte>& file, bool code)
{
	elf::Headers h;
	(void)elf::read_headers(file, file.size(), kLimits, h);
	for (uint32_t i = h.count; i-- > 0;) {
		if (h.segments[i].exec == code && h.segments[i].filesz != 0) {
			return h.segments[i].offset + h.segments[i].filesz - 1;
		}
	}
	return 0;
}

Image named(kaos_handle_t text)
{
	Image i;
	i.text = text;
	i.image = text + 1;
	return i;
}
Hash hash_of(uint8_t n)
{
	Hash h{};
	h[0] = n;
	return h;
}
constexpr uint64_t kMiB = uint64_t{1} << 20;

} // namespace

KTEST_CASE(loader_image, whole)
{
	TestFile file;
	TestRooms rooms;
	FileImage m;
	ErrorDetail detail;
	REQUIRE(read_image(file, rooms, kLimits, KAOS_LOAD_DIGEST, m, detail) == 0);
	CHECK(m.version == 1 && holds(m, file.bytes) && rooms.rooms == 2);
	// Segments on pages of their own: none has another's byte behind its own.
	CHECK(m.image.segment_count >= 3 && m.text.pages != 0 && m.data.pages != 0);
	uint8_t sum[32];
	bootfs::Blake3 h;
	h.update({reinterpret_cast<const uint8_t*>(file.bytes.data()), file.bytes.size()});
	h.finish(sum);
	CHECK(std::equal(m.digest.begin(), m.digest.end(), sum));

	// What no segment has changes the digest and not the contents: the two share an image.
	TestFile longer;
	longer.bytes.resize(longer.bytes.size() + 5000, std::byte{7});
	FileImage n;
	REQUIRE(read_image(longer, rooms, kLimits, KAOS_LOAD_DIGEST, n, detail) == 0);
	CHECK(n.content == m.content && n.digest != m.digest);
	rooms.drop(n.text);
	rooms.drop(n.data);
	longer.bytes[byte_in(longer.bytes, true)] ^= std::byte{1};
	REQUIRE(read_image(longer, rooms, kLimits, 0, n, detail) == 0);
	CHECK(n.content != m.content);
	for (Room* r : {&n.text, &n.data, &m.text, &m.data}) {
		rooms.drop(*r);
	}
	CHECK(rooms.rooms == 0);
}

KTEST_CASE(loader_image, refused)
{
	TestRooms rooms;
	FileImage m;
	ErrorDetail detail;
	TestFile file;
	const auto error = [&] {
		return read_image(file, rooms, kLimits, KAOS_LOAD_DIGEST, m, detail);
	};
	file.bytes.clear();
	CHECK(error() == KAOS_LOADER_NOT_AN_IMAGE);
	file.bytes.assign(100'000, std::byte{'x'});
	CHECK(error() == KAOS_LOADER_NOT_AN_IMAGE);
	file.bytes = sample();
	file.bytes.resize(byte_in(file.bytes, true)); // cut off within a segment
	CHECK(error() == KAOS_LOADER_NOT_AN_IMAGE);
	file.bytes = sample();
	rooms.most = 0;
	CHECK(error() == KAOS_LOADER_NO_MEMORY);
	rooms.most = ~uint64_t{0};
	const elf::Limits old{.abi_version = 0x20000, .isa_have = 7};
	CHECK(read_image(file, rooms, old, 0, m, detail) == KAOS_LOADER_NEEDS_ABI);
	file.before_read = [](TestFile& f, uint32_t n) { f.bytes.resize(n > 1 ? 10 : f.bytes.size()); };
	CHECK(error() == KAOS_LOADER_IO && int32_t(detail.word[0]) == kShorter);
	CHECK(rooms.rooms == 0);
}

// `loader.race`: a writer changes text and data together, at any moment of the reading. An image
// that comes out is one version, never the text of one with the data of another.
KTEST_CASE(loader_image, race)
{
	TestRooms rooms;
	uint32_t good = 0, changing = 0;
	for (uint32_t round = 0; round < 2000; round++) {
		TestFile file;
		const uint64_t text = byte_in(file.bytes, true), data = byte_in(file.bytes, false);
		file.bytes[text] = file.bytes[data] = std::byte{0};
		uint32_t left = 1 + round % 4;
		file.before_read = [&, step = round / 4 % 7](TestFile& f, uint32_t n) {
			if (left != 0 && n % 7 == step) {
				left--;
				f.now++;
				f.bytes[text] = f.bytes[data] = std::byte(f.now);
			}
		};
		FileImage m;
		ErrorDetail detail;
		const uint32_t error =
		    read_image(file, rooms, kLimits, round % 2 == 0 ? KAOS_LOAD_DIGEST : 0, m, detail);
		changing += error == KAOS_LOADER_CHANGING ? 1 : 0;
		if (error == 0) {
			good++;
			REQUIRE(m.version == file.now && holds(m, file.bytes));
			rooms.drop(m.text);
			rooms.drop(m.data);
		} else {
			REQUIRE(error == KAOS_LOADER_CHANGING);
		}
		REQUIRE(rooms.rooms == 0);
	}
	CHECK(good > 100 && changing > 100);
}

// `loader.liar`: a server that gives other headers at the second read, and says that nothing has
// changed. What comes out is checked as it is, so a lie is an image that is refused.
KTEST_CASE(loader_image, liar)
{
	TestRooms rooms;
	uint32_t refused = 0;
	constexpr uint32_t kBytes = 64 + 56 * 8; // the ELF header and the program headers
	for (uint32_t at = 0; at < kBytes; at++) {
		TestFile file;
		file.after_read = [&](uint32_t n, uint64_t offset, std::span<std::byte> to) {
			if (n > 1 && at >= offset && at - offset < to.size()) {
				to[at - offset] ^= std::byte{0x10};
			}
		};
		FileImage m;
		ErrorDetail detail;
		const uint32_t error = read_image(file, rooms, kLimits, 0, m, detail);
		if (error == 0) {
			// It may be a field that has no meaning here; then the rules hold for the copy.
			elf::Headers h;
			const kaos_image_segment& first = m.image.segments[0];
			REQUIRE(elf::read_headers({place(m, first), first.filesz}, file.bytes.size(), kLimits,
			                          h) == elf::Error::Ok);
			REQUIRE(h.count == m.image.segment_count && h.entry == m.image.entry);
			rooms.drop(m.text);
			rooms.drop(m.data);
		} else {
			refused++;
		}
		REQUIRE(rooms.rooms == 0);
	}
	CHECK(refused > 50);
}

// `loader.share`: 40 teams, two copies of one file, one image.
// The resources, for who asks for them: the section's own bytes, whatever the image is.
KTEST_CASE(loader_image, resources)
{
	const std::vector<std::byte> section = read_file(KAOS_ELF_RSRC_DATA);
	TestRooms rooms;
	FileImage m, plain;
	ErrorDetail detail;
	TestFile file;
	const uint32_t all = uint32_t{KAOS_LOAD_DIGEST} | KAOS_LOAD_RESOURCES;
	const auto drop = [&](FileImage& i) {
		for (Room* r : {&i.text, &i.data, &i.rsrc}) {
			rooms.drop(*r);
		}
	};
	REQUIRE(read_image(file, rooms, kLimits, all, plain, detail) == 0);
	CHECK(plain.rsrc.at == nullptr && plain.rsrc_size == 0); // it has none
	file.bytes = read_file(KAOS_ELF_RSRC);
	REQUIRE(read_image(file, rooms, kLimits, KAOS_LOAD_DIGEST, m, detail) == 0);
	CHECK(m.rsrc.at == nullptr && m.rsrc_size == 0); // nobody asked
	const Hash content = m.content;
	drop(m);
	REQUIRE(read_image(file, rooms, kLimits, all, m, detail) == 0);
	CHECK(m.rsrc_size == section.size() &&
	      std::memcmp(m.rsrc.at, section.data(), section.size()) == 0);
	CHECK(m.digest == digest_of(file.bytes) && m.content == content);
	drop(m);

	// A server that gives other resources at each read: what the digest says of them is
	// what they are.
	elf::Part table, names, found;
	const auto part = [&](const elf::Part& p) {
		return elf::Bytes(file.bytes).subspan(p.offset, p.size);
	};
	REQUIRE(elf::section_table(file.bytes, file.bytes.size(), table) == elf::Error::Ok &&
	        elf::section_names(file.bytes, part(table), file.bytes.size(), names) ==
	            elf::Error::Ok &&
	        elf::find_section(part(table), part(names), kResources, file.bytes.size(), found) ==
	            elf::Error::Ok);
	const uint64_t at = found.offset + 5;
	uint32_t seen = 0;
	file.after_read = [&](uint32_t, uint64_t offset, std::span<std::byte> to) {
		if (at >= offset && at - offset < to.size()) {
			to[at - offset] ^= std::byte(seen++);
		}
	};
	REQUIRE(read_image(file, rooms, kLimits, all, m, detail) == 0);
	std::vector<std::byte> had = file.bytes;
	std::copy_n(m.rsrc.at, m.rsrc_size, had.begin() + ptrdiff_t(found.offset));
	CHECK_MSG(m.digest == digest_of(had), "the digest is of other resources than are given");
	drop(m);
	file.after_read = nullptr;

	// A table that leads out of the file, and one that would be too large.
	const std::vector<std::byte> good = file.bytes;
	elf::Ehdr h{};
	const auto with = [&](auto change) {
		std::memcpy(&h, good.data(), sizeof h);
		change(h);
		file.bytes = good;
		std::memcpy(file.bytes.data(), &h, sizeof h);
		return read_image(file, rooms, kLimits, all, m, detail);
	};
	CHECK(with([&](elf::Ehdr& e) { e.shoff = good.size() - 10; }) == KAOS_LOADER_NOT_AN_IMAGE);
	CHECK(with([](elf::Ehdr& e) { e.shoff = ~uint64_t{0} - 8; }) == KAOS_LOADER_NOT_AN_IMAGE);
	CHECK(with([](elf::Ehdr& e) { e.shnum = 60000; }) == KAOS_LOADER_NOT_AN_IMAGE);
	CHECK(with([](elf::Ehdr& e) { e.shstrndx = e.shnum; }) == KAOS_LOADER_NOT_AN_IMAGE);
	CHECK(detail.word[0] == uint64_t(elf::Error::BadSection));
	CHECK(read_image(file, rooms, kLimits, KAOS_LOAD_DIGEST, m, detail) == 0); // it runs as it is
	drop(m);
	drop(plain);
	CHECK(rooms.rooms == 0);
}

KTEST_CASE(loader_cache, resources)
{
	Cache c({.idle = 100 * kMiB});
	const FileKey one{.volume = 4, .node = 1}, two{.volume = 4, .node = 2};
	Entry& e = c.add(named(10), kMiB, hash_of(1));
	Resources r{.memory = 50, .size = 1000}, got;
	c.identify(one, 1, e, nullptr);
	CHECK(c.by_file(one, 1, nullptr) == &e && c.by_file(one, 1, nullptr, &got) == nullptr);
	c.identify(one, 1, e, nullptr, &r);
	CHECK(c.by_file(one, 1, nullptr, &got) == &e && got.memory == 50 && got.size == 1000);
	CHECK(c.idle_bytes() == kMiB + 1000);
	c.identify(one, 1, e, nullptr); // it is not forgotten
	CHECK(c.by_file(one, 1, nullptr, &got) == &e && c.take_dead().empty());
	// The same image in another file, which has none.
	r = {};
	c.identify(two, 1, e, nullptr, &r);
	CHECK(c.by_file(two, 1, nullptr, &got) == &e && got.memory == 0);
	// Another version of the file.
	r = {.memory = 51, .size = 10};
	c.identify(one, 2, e, nullptr, &r);
	CHECK(c.take_dead() == std::vector<kaos_handle_t>{50} && c.idle_bytes() == kMiB + 10);
	c.identify(one, 3, e, nullptr);
	CHECK(c.take_dead() == std::vector<kaos_handle_t>{51} && c.idle_bytes() == kMiB);
	CHECK(c.by_file(one, 3, nullptr, &got) == nullptr);
	r = {.memory = 52, .size = 10};
	c.identify(one, 3, e, nullptr, &r);
	c.forget_volume(4);
	CHECK(c.take_dead() == std::vector<kaos_handle_t>{52} && c.idle_bytes() == kMiB);
	r = {.memory = 53, .size = 10};
	c.identify(one, 3, e, nullptr, &r);
	c.trim(0);
	const std::vector<kaos_handle_t> dead = c.take_dead();
	CHECK(dead.size() == 3 && std::ranges::contains(dead, 53U) && c.idle_bytes() == 0);
}

KTEST_CASE(loader_cache, share)
{
	Cache c({.idle = 0});
	const Hash content = hash_of(1), whole = hash_of(2);
	Hash got{};
	for (uint64_t team = 1; team <= 40; team++) {
		c.open(team, 0, team, 0);
		const FileKey file{.volume = 4, .node = team % 2};
		Entry* e = c.by_file(file, 7, nullptr);
		e = e != nullptr ? e : c.by_content(content);
		e = e != nullptr ? e : &c.add(named(10 * team), kMiB, content);
		c.identify(file, 7, *e, nullptr);
		REQUIRE(c.use(team, *e));
	}
	CHECK(c.images() == 1);
	Entry* const e = c.by_file({.volume = 4, .node = 0}, 7, nullptr);
	REQUIRE(e != nullptr);
	CHECK(e->sessions == 40 && e->image.id >= kFirstId);
	// Another version of the contents, another volume, and a digest that nobody has asked for yet.
	CHECK(c.by_file({.volume = 4, .node = 0}, 8, nullptr) == nullptr);
	CHECK(c.by_file({.volume = 5, .node = 0}, 7, nullptr) == nullptr);
	CHECK(c.by_file({.volume = 4, .node = 0}, 7, &got) == nullptr);
	// The digest is the file's and not the image's.
	c.identify({.volume = 4, .node = 0}, 7, *e, &whole);
	CHECK(c.by_file({.volume = 4, .node = 0}, 7, &got) == e && got == whole);
	CHECK(c.by_file({.volume = 4, .node = 1}, 7, &got) == nullptr);
	c.identify({.volume = 4, .node = 0}, 7, *e, nullptr); // it is not forgotten
	CHECK(c.by_file({.volume = 4, .node = 0}, 7, &got) == e);
	c.identify({.volume = 4, .node = 0}, 8, *e, nullptr); // but it was that version's
	CHECK(c.by_file({.volume = 4, .node = 0}, 8, &got) == nullptr);
	c.forget_volume(4);
	CHECK(c.by_file({.volume = 4, .node = 1}, 7, nullptr) == nullptr && c.by_content(content) == e);
	// More copies than are remembered.
	for (uint64_t node = 0; node < 1000; node++) {
		c.identify({.volume = 9, .node = node}, 1, *e, nullptr);
	}
	CHECK(e->files.size() == kFilesOfImage);
	CHECK(c.by_file({.volume = 9, .node = 999}, 1, nullptr) == e);
	CHECK(c.by_file({.volume = 9, .node = 1}, 1, nullptr) == nullptr);
	for (uint64_t team = 1; team <= 40; team++) {
		CHECK(c.images() == 1);
		c.gone(team);
	}
	CHECK(c.images() == 0 && c.sessions() == 0 && c.take_dead().size() == 2);
	CHECK(c.by_file({.volume = 9, .node = 999}, 1, nullptr) == nullptr);
}

// `loader.limit`: who loads what nobody else has is stopped; who loads what all have is not.
KTEST_CASE(loader_cache, limit)
{
	Cache c({.idle = 0, .text = 10 * kMiB, .images = 100});
	uint8_t n = 0;
	const auto add = [&](uint64_t bytes) -> Entry& { return c.add(named(1), bytes, hash_of(++n)); };
	for (uint64_t s = 1; s <= 20; s++) {
		c.open(s, 0, s, 0);
	}
	std::vector<Entry*> kits;
	for (int i = 0; i < 20; i++) { // the kits: 20 MiB, and all have them
		Entry& e = add(kMiB);
		Cache::pin(e);
		kits.push_back(&e);
	}
	for (uint32_t i = 0; i < 9; i++) {
		REQUIRE(c.use(1, *kits[i]));
	}
	for (uint64_t s = 2; s <= 20; s++) {
		for (uint32_t i = 0; i < 9; i++) {
			REQUIRE(c.use(s, *kits[i]));
		}
	}
	for (uint32_t i = 9; i < 20; i++) {
		for (uint64_t s = 1; s <= 20; s++) {
			CHECK(c.use(s, *kits[i]));
		}
	}
	// Session 1 loads files of its own: ten of them do not fit beside its share of the kits.
	uint32_t own = 0;
	while (own < 50 && c.use(1, add(kMiB))) {
		own++;
	}
	CHECK(own == 9);
	c.trim(0);
	CHECK(c.images() == 20 + 9); // the one that was refused has gone
	CHECK(c.use(2, add(kMiB)));  // the neighbour's own
	// By number.
	Cache many({.idle = 0, .text = 10 * kMiB, .images = 100});
	many.open(1, 0, 1, 0);
	uint32_t count = 0;
	while (count < 200) {
		Hash h = hash_of(uint8_t(count));
		h[1] = uint8_t(count >> 8);
		if (!many.use(1, many.add(named(1), 1, h))) {
			break;
		}
		count++;
	}
	CHECK(count == 100);
}

// A tool that opens sessions for others, and these for others again, is one family.
KTEST_CASE(loader_cache, family)
{
	Cache c({.idle = 0, .text = 10 * kMiB, .images = 100});
	c.open(1, 0, 1, 0);
	uint64_t last = 1;
	uint32_t loaded = 0;
	for (uint64_t s = 2; s < 50; s++) {
		const uint64_t family = c.family_of(last);
		CHECK(family == 1);
		c.open(s, 0, s, family);
		loaded += c.use(s, c.add(named(1), 9 * kMiB, hash_of(uint8_t(s)))) ? 1 : 0;
		last = s;
	}
	CHECK(loaded == 4);
	c.open(100, 0, 100, 0); // of no family
	CHECK(c.use(100, c.add(named(1), 9 * kMiB, hash_of(200))));
	for (uint64_t s = 1; s < 50; s++) {
		c.gone(s);
	}
	CHECK(c.images() == 1 && c.sessions() == 1);
}

// `loader.evict`: the longest unused first; not one that a team uses, nor one whose answer is on
// its way.
KTEST_CASE(loader_cache, evict)
{
	Cache c({.idle = 3 * kMiB});
	c.open(1, 0, 1, 0);
	std::vector<uint64_t> ids;
	for (uint8_t i = 0; i < 6; i++) {
		Entry& e = c.add(named(uint64_t{10} * (i + 1)), kMiB, hash_of(i));
		REQUIRE(c.use(1, e));
		ids.push_back(e.image.id);
	}
	c.trim();
	CHECK(c.images() == 6 && c.idle_bytes() == 0);
	REQUIRE(c.use(1, *c.by_content(hash_of(5)))); // twice: one RELEASE does not free it
	for (const uint32_t i : {2U, 0U, 4U, 5U}) {
		c.release(1, ids[i]);
	}
	CHECK(c.images() == 6 && c.idle_bytes() == 3 * kMiB);
	c.release(1, ids[0]);          // it has none of it any more
	c.release(1, uint64_t{12345}); // nor ever had
	c.release(1, ids[1]);
	CHECK(c.images() == 5 && c.by_content(hash_of(2)) == nullptr);
	CHECK(c.take_dead() == std::vector<kaos_handle_t>({30, 31}));
	// Used again: no longer idle, and it goes last of all then.
	Entry* const again = c.by_content(hash_of(0));
	REQUIRE(again != nullptr && c.use(1, *again));
	CHECK(c.idle_bytes() == 2 * kMiB);
	c.release(1, ids[0]);
	Entry* const sent = c.by_content(hash_of(4));
	REQUIRE(sent != nullptr);
	Cache::pin(*sent);
	c.trim(0);
	CHECK(c.images() == 3 && c.by_content(hash_of(4)) == sent);
	CHECK(c.by_content(hash_of(3)) != nullptr && c.by_content(hash_of(5)) != nullptr);
	CHECK(c.used_by(1, ids[5]) != nullptr && c.used_by(1, ids[4]) == nullptr);
	c.unpin(*sent);
	c.trim(0);
	CHECK(c.images() == 2);
	// Who asked for it has died meanwhile.
	CHECK(c.use(77, c.add(named(5), kMiB, hash_of(9))));
	CHECK(c.idle_bytes() == kMiB);
}
