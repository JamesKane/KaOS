// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The partition tables of LLD-06.2 §4.11: what is told of good disks, and what of bad ones.
#include "partition_fixture.hpp"

#include <cstdlib>
#include <kaos/ktest/ktest.hpp>
#include <memory>
#include <random>
#include <string_view>

using namespace partition_fixture;

namespace {

// Of something that is a disk.
std::unique_ptr<Table> looked(Disk& d)
{
	auto t = std::make_unique<Table>();
	if (!look(d, d.block, d.blocks, *t)) {
		std::abort();
	}
	return t;
}
std::string_view name(const Entry& e)
{
	return {e.name, e.name_size};
}

} // namespace

KTEST_CASE(partition, crc)
{
	const std::string_view s = "123456789";
	CHECK(crc32({reinterpret_cast<const uint8_t*>(s.data()), s.size()}) == 0xCBF43926);
	CHECK(crc32({}) == 0);
}

KTEST_CASE(partition, gpt)
{
	for (const uint32_t block : {512U, 1024U, 4096U}) {
		Disk d(block, 4096);
		// U+1F600 as a pair, a half pair, and a name of all 36 units.
		d.gpt({{.first = d.first_usable(), .last = 999, .name = u"system"},
		       {.type = 0},
		       {.first = 1000, .last = 1999, .name = u"h\u00F6me \U0001F600", .type = 2},
		       {.first = 2000, .last = 2000, .name = std::u16string(1, char16_t(0xD83D)) + u"x"},
		       {.first = 2001, .last = d.last_usable(), .name = std::u16string(36, u'\u20AC')}});
		const auto t = looked(d);
		REQUIRE(t->kind == Kind::Gpt && t->count == 4);
		CHECK(!t->second);
		CHECK(!t->damaged && t->left_out == 0);
		CHECK(t->disk[0] == 0xD1);
		CHECK(t->entries[0].number == 1 && t->entries[0].first == d.first_usable() &&
		      t->entries[0].count == 1000 - d.first_usable() && name(t->entries[0]) == "system");
		CHECK(t->entries[1].number == 3 && t->entries[1].type[0] == 2 &&
		      t->entries[1].unique[0] == 3 && name(t->entries[1]) == "h\u00F6me \U0001F600");
		CHECK(t->entries[2].count == 1 && name(t->entries[2]) == "\uFFFDx");
		CHECK(t->entries[3].first + t->entries[3].count - 1 == d.last_usable() &&
		      t->entries[3].name_size == 108);
	}
}

KTEST_CASE(partition, second_copy)
{
	Disk d(512, 2048);
	d.gpt({{.first = 100, .last = 199, .name = u"a"}});
	// Each way that the first copy can be bad: the second is taken, and says so.
	const std::vector<uint8_t> good = d.bytes;
	for (int how = 0; how < 7; how++) {
		d.bytes = good;
		d.bad = ~uint64_t{0};
		uint8_t* h = d.at(1);
		switch (how) {
		case 0:
			h[0] ^= 1; // the signature
			break;
		case 1:
			h[40] ^= 1; // a number, with the old checksum
			break;
		case 2:
			d.at(2)[5] ^= 1; // the table
			break;
		case 3:
			put64(h + 24, 2); // it says it is elsewhere
			d.seal(1);
			break;
		case 4:
			put32(h + 84, 64); // entries too small
			d.seal(1);
			break;
		case 5:
			put32(h + 80, 1 << 20); // a table larger than any
			d.seal(1);
			break;
		default:
			d.bad = 1; // it cannot be read
			break;
		}
		const auto t = looked(d);
		CHECK_MSG(t->kind == Kind::Gpt && t->second && t->count == 1 && t->entries[0].first == 100,
		          "the second copy is not taken");
	}
	// Both bad: a table was meant, so nothing is told. Not the whole disk as a volume.
	d.bytes = good;
	d.at(1)[0] ^= 1;
	d.at(d.blocks - 1)[0] ^= 1;
	const auto t = looked(d);
	CHECK(t->kind == Kind::Gpt && t->damaged && t->count == 0);
}

KTEST_CASE(partition, bad_entries)
{
	Disk d(512, 4096);
	d.gpt({{.first = 100, .last = 199, .name = u"a"},
	       {.first = 150, .last = 300, .name = u"overlaps a"},
	       {.first = 10, .last = 20, .name = u"in the table"},
	       {.first = 500, .last = 400, .name = u"backwards"},
	       {.first = 4000, .last = 5000, .name = u"past the end"},
	       {.first = 199, .last = 199, .name = u"a's last block"},
	       {.first = 200, .last = 299, .name = u"b"},
	       {.first = 0, .last = ~uint64_t{0}, .name = u"all"},
	       {.first = 50, .last = 99, .name = u"before a"}});
	const auto t = looked(d);
	REQUIRE(t->kind == Kind::Gpt);
	CHECK_MSG(t->count == 3 && t->left_out == 6, "an entry on another's blocks is told");
	CHECK(name(t->entries[0]) == "a" && name(t->entries[1]) == "b" &&
	      name(t->entries[2]) == "before a" && t->entries[2].number == 9);
}

KTEST_CASE(partition, mbr)
{
	Disk d(512, 10000);
	d.mbr_entry(0, 0x0C, 63, 1000, 0x80);
	d.mbr_entry(1, 0x05, 2000, 3000); // extended
	d.mbr_entry(2, 0x83, 5000, 5000);
	d.mbr_entry(3, 0x83, 900, 500); // on the first one
	auto t = looked(d);
	REQUIRE(t->kind == Kind::Mbr && t->count == 2);
	CHECK(t->left_out == 2 && t->entries[0].mbr_type == 0x0C && t->entries[0].first == 63 &&
	      t->entries[0].flags == 4 && t->entries[1].number == 3 && t->entries[1].count == 5000);
	d.mbr_entry(2, 0x83, 5000, 5001); // one block past the end
	t = looked(d);
	CHECK(t->kind == Kind::Mbr && t->count == 1 && t->left_out == 3);
}

KTEST_CASE(partition, whole)
{
	// Nothing; a boot sector with code where the entries would be; the signature and no entry.
	for (int how = 0; how < 3; how++) {
		Disk d(512, 100);
		if (how == 1) {
			d.mbr_entry(0, 0x0C, 1, 50, 0x33);
		} else if (how == 2) {
			d.mbr_entry(0, 0, 0, 0);
		}
		const auto t = looked(d);
		CHECK(t->kind == Kind::Whole && t->count == 1 && t->entries[0].first == 0 &&
		      t->entries[0].count == 100 && t->entries[0].number == 0);
	}
	// A disk too small for a GPT is not asked for one.
	Disk small(512, 40);
	CHECK(looked(small)->kind == Kind::Whole && small.reads == 1);
	// Not a disk.
	Disk d(512, 100);
	d.bad = 0;
	Table t;
	CHECK(!look(d, 512, 100, t));
	CHECK(!look(d, 513, 100, t) && !look(d, 256, 100, t) && !look(d, 8192, 100, t) &&
	      !look(d, 512, 0, t));
}

// Tables with any numbers: what is told is inside the disk, and no two share a block.
KTEST_CASE(partition, random)
{
	std::mt19937_64 rng(kt_.seed + 1);
	for (int round = 0; round < 300; round++) {
		Disk d(512, 500 + rng() % 4000);
		std::vector<Part> parts;
		for (uint64_t i = 0, n = rng() % 20; i < n; i++) {
			const uint64_t a = rng() % (d.blocks + 100), b = rng() % 4 == 0 ? rng() : rng() % 600;
			parts.push_back({.first = a, .last = a + b, .name = u"p", .type = uint8_t(rng() % 3)});
		}
		d.gpt(parts);
		const auto t = looked(d);
		REQUIRE(t->kind == Kind::Gpt);
		std::vector<bool> used(d.blocks);
		for (uint32_t i = 0; i < t->count; i++) {
			const Entry& e = t->entries[i];
			REQUIRE(e.count != 0 && e.first >= d.first_usable() &&
			        e.first + e.count - 1 <= d.last_usable());
			for (uint64_t b = e.first; b < e.first + e.count; b++) {
				REQUIRE(!used[b]);
				used[b] = true;
			}
		}
	}
}
