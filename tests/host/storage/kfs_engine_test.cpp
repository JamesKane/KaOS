// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.4 §8: the engine on a disk in memory.
#include "harness.hpp"

#include <algorithm>
#include <cstdio>
#include <kaos/ktest/ktest.hpp>

using namespace kaos::kfs;
using namespace kaos::test;

namespace {

constexpr u64 kUnits = 64 * kMiB / 512;
constexpr u32 kFile = kModeFile | 0644, kDir = kModeDir | 0755;

Bytes K(const std::string& s)
{
	return {reinterpret_cast<const u8*>(s.data()), s.size()};
}

std::string pattern(std::size_t n, unsigned seed)
{
	std::string s(n, '\0');
	for (std::size_t i = 0; i < n; i++) {
		s[i] = char('a' + (i * 7 + std::size_t{seed} * 13 + i / 4096) % 26);
	}
	return s;
}

} // namespace

KTEST_CASE(kfs_engine, format_mount)
{
	BlockSim disk({.units = kUnits, .seed = kt_.seed + 1});
	Fs fs(disk);
	REQUIRE(fs.format().done());
	REQUIRE(fs.mount().done());
	Inode root{};
	REQUIRE(fs.run([&] { return fs.engine.stat(kRootIno, root); }).done());
	CHECK((root.mode & kModeType) == kModeDir && root.links == 1 && root.size == 0);
	CHECK(fs.engine.superblock().txn == 2 && fs.engine.open_txn() == 3);

	u64 dir = 0, small = 0, big = 0, link = 0;
	REQUIRE(fs.create(kRootIno, "docs", kDir, dir).done());
	REQUIRE(fs.create(dir, "small.txt", kFile, small).done());
	REQUIRE(fs.create(dir, "big.bin", kFile, big).done());
	REQUIRE(fs.create(kRootIno, "link", kModeLink | 0777, link, "docs/small.txt").done());
	CHECK(fs.create(dir, "small.txt", kFile, small).error == Error::Exists);
	REQUIRE(fs.write(small, 0, "hello, world").done());
	const std::string contents = pattern(300'000, 1);
	REQUIRE(fs.write(big, 0, contents).done());
	REQUIRE(fs.write(big, 100'000, "XYZ").done());
	std::string expect = contents;
	expect.replace(100'000, 3, "XYZ");
	std::string got;
	REQUIRE(fs.read_all(big, got).done());
	CHECK(got == expect);
	REQUIRE(fs.commit().done());
	CHECK(fs.engine.durable_txn() == 3);
	{
		REQUIRE(fs.unmount().done());
	}

	// Another engine, the same disk: everything comes from the blocks.
	Fs again(disk);
	REQUIRE(again.mount().done());
	DirEntry e;
	REQUIRE(again.run([&] { return again.engine.lookup(kRootIno, "docs", e); }).done());
	CHECK(e.ino == dir && e.type == kDtDir);
	REQUIRE(again.run([&] { return again.engine.lookup(dir, "big.bin", e); }).done());
	REQUIRE(again.read_all(e.ino, got).done());
	CHECK(got == expect);
	REQUIRE(again.read_all(small, got).done());
	CHECK(got == "hello, world");
	REQUIRE(again.read_all(link, got).done());
	CHECK(got == "docs/small.txt");
	CHECK(again.run([&] { return again.engine.lookup(dir, "none", e); }).error == Error::NoEntry);
	std::vector<std::string> names;
	bool end = false;
	for (u64 after = 0; !end;) {
		REQUIRE(again.run([&] { return again.engine.read_dir(dir, after, e, end); }).done());
		if (!end) {
			names.push_back(e.name);
			after = e.sequence;
		}
	}
	CHECK(names == std::vector<std::string>({"small.txt", "big.bin"}));
	REQUIRE(again.unmount().done());
}

#include "workload.hpp"

namespace {

std::string problems(const CheckReport& r)
{
	std::string all;
	for (const std::string& p : r.problems) {
		all += p + "\n";
	}
	return all;
}

} // namespace

// LLD-06.4 §8 `kfs.engine`: random operations against the model. After each commit the volume
// is checked as an image, and now and then everything is read back by a second engine.
KTEST_CASE(kfs_engine, random)
{
	for (u64 round = 0; round < 6; round++) {
		BlockSim disk({.units = kUnits, .seed = kt_.seed + round});
		Fs fs(disk);
		// Small nodes make deep trees; one copy and the other checksum have their own paths.
		REQUIRE(fs.format({.node_shift = round % 3 == 0 ? 14u : 12u,
		                   .single = round % 2 == 1,
		                   .blake3 = round == 4})
		            .done());
		REQUIRE(fs.mount().done());
		Runner run(fs, nullptr);
		std::mt19937_64 rng(kt_.seed * 1000 + round);
		REQUIRE(fs.run([&] { return fs.engine.create_index("test:tag", kTypeString); }).done());
		REQUIRE(fs.run([&] { return fs.engine.create_index("test:n", kTypeInt32); }).done());
		run.done += 2;
		run.after.resize(3, run.model);
		for (unsigned step = 0; step < 1500; step++) {
			const Do d = random_do(rng, run.model);
			if (!run.apply(d)) {
				std::fprintf(stderr, "round %llu step %u: %s\n",
				             static_cast<unsigned long long>(round), step, run.wrong.c_str());
				REQUIRE(false);
			}
			if (d.kind == Do::Commit || step % 250 == 249) {
				REQUIRE(fs.settle().done());
				REQUIRE(fs.commit().done());
				const CheckReport report = check_disk(
				    [&](u64 unit, u32 units, u8* to) {
					    std::memcpy(to, disk.image().data() + unit * 512, std::size_t{units} * 512);
				    },
				    kUnits * 512);
				if (!report.ok()) {
					std::fprintf(stderr, "round %llu step %u (%s):\n%s",
					             static_cast<unsigned long long>(round), step, d.text().c_str(),
					             problems(report).c_str());
					REQUIRE(false);
				}
				const auto diff = differ(fs, run.model);
				CHECK_MSG(!diff, "the volume is not the model");
				if (diff) {
					std::fprintf(stderr, "round %llu step %u: %s\n",
					             static_cast<unsigned long long>(round), step, diff->c_str());
					return;
				}
			}
		}
		for (const u64 ino : std::set<u64>(run.model.open)) {
			REQUIRE(run.apply({.kind = Do::Release, .a = ino}));
		}
		// The run did something: most operations worked, and the tree has more than a few nodes.
		CHECK(run.done > 600);
		CHECK(run.model.nodes.size() > 5);
		if (kt_.seed == 0 && round == 0) {
			std::fprintf(stderr,
			             "kfs_engine/random: %llu operations done, %zu nodes, transaction %llu\n",
			             static_cast<unsigned long long>(run.done), run.model.nodes.size(),
			             static_cast<unsigned long long>(fs.engine.open_txn()));
		}
		REQUIRE(fs.unmount().done());
		Fs again(disk);
		REQUIRE(again.mount().done());
		const auto diff = differ(again, run.model);
		if (diff) {
			std::fprintf(stderr, "round %llu after the mount: %s\n",
			             static_cast<unsigned long long>(round), diff->c_str());
		}
		CHECK(!diff);
		CHECK(again.events.lines.empty());
	}
}

namespace {

std::vector<u8> snapshot(BlockSim& disk)
{
	return disk.image();
}

CheckReport check_image(const std::vector<u8>& image, bool data = true)
{
	return check_disk(
	    [&](u64 unit, u32 units, u8* to) {
		    std::memcpy(to, image.data() + unit * 512, std::size_t{units} * 512);
	    },
	    image.size(), data);
}

} // namespace

// LLD-06.4 §8 `kfs.full`: fill the volume, delete everything, again and again. Every delete
// works, and the space comes back.
KTEST_CASE(kfs_engine, full)
{
	BlockSim disk({.units = kUnits, .seed = kt_.seed + 1});
	Fs fs(disk);
	REQUIRE(fs.format().done());
	REQUIRE(fs.mount().done());
	const u64 at_start = fs.engine.info().free_blocks;
	const std::string piece = pattern(1 << 20, 3);
	for (unsigned round = 0; round < 12; round++) {
		std::vector<std::string> names;
		bool was_full = false;
		const bool huge = round % 3 == 2; // one file that takes it all
		u64 ino = 0;
		for (unsigned i = 0; i < 200 && !was_full; i++) {
			if (!huge || i == 0) {
				names.push_back("f" + std::to_string(i));
				Step s = fs.create(kRootIno, names.back(), kFile, ino);
				if (s.error == Error::Full) {
					names.pop_back();
					was_full = true;
					break;
				}
				REQUIRE(s.done());
			}
			Inode n{};
			REQUIRE(fs.run([&] { return fs.engine.stat(ino, n); }).done());
			Step s = fs.run([&] { return fs.engine.write(ino, n.size, K(piece)); });
			if (s.error == Error::Full) {
				// Once: a commit may bring space back.
				REQUIRE(fs.commit().done());
				REQUIRE(fs.commit().done());
				s = fs.run([&] { return fs.engine.write(ino, n.size, K(piece)); });
			}
			was_full = s.error == Error::Full;
			REQUIRE(was_full || s.done());
			if (i % 4 == 3) {
				REQUIRE(fs.commit().done());
			}
		}
		CHECK(was_full);
		CHECK(fs.engine.info().free_blocks < 1024);
		for (const std::string& name : names) {
			const Step s = fs.run([&] { return fs.engine.remove(kRootIno, name); });
			CHECK_MSG(s.done(), "a delete on a full volume must work");
			REQUIRE(fs.settle().done());
		}
		REQUIRE(!fs.engine.read_only());
		REQUIRE(fs.commit().done());
		REQUIRE(fs.commit().done());
		REQUIRE(fs.commit().done());
		CHECK(!fs.engine.read_only());
		// What comes back is all of it, but for a few nodes of the trees.
		CHECK(fs.engine.info().free_blocks + 64 >= at_start);
	}
	const CheckReport report = check_image(snapshot(disk));
	CHECK_MSG(report.ok(), "kfs_check after filling and emptying");
	if (!report.ok()) {
		std::fprintf(stderr, "%s", problems(report).c_str());
	}
	CHECK(fs.events.lines.empty());
}

// LLD-06.4 §8 `kfs.disk-errors`: each write and each flush of a commit fails once. The commit
// is given up, the volume is read-only, and what is on the disk is the transaction before.
KTEST_CASE(kfs_engine, disk_errors)
{
	const std::vector<u8> fresh = [] {
		BlockSim disk({.units = kUnits, .seed = 9});
		Fs fs(disk);
		return fs.format().done() ? disk.image() : std::vector<u8>();
	}();
	REQUIRE(!fresh.empty());
	unsigned gave_up = 0;
	for (unsigned nth = 1; nth < 40; nth++) {
		for (const bool flush : {false, true}) {
			if (flush && nth > 2) {
				continue;
			}
			BlockSim disk({.units = kUnits, .seed = kt_.seed + nth}, fresh);
			Fs fs(disk);
			REQUIRE(fs.mount().done());
			Runner run(fs, nullptr);
			REQUIRE(run.apply({.kind = Do::Dir, .a = 1, .name = "d"}));
			REQUIRE(run.apply({.kind = Do::File, .a = 2, .name = "f"}));
			REQUIRE(run.apply({.kind = Do::Write, .a = 3, .b = 0, .data = filler(50000, 1)}));
			REQUIRE(fs.commit().done());
			const Model before = run.model;
			REQUIRE(run.apply({.kind = Do::Write, .a = 3, .b = 20000, .data = filler(50000, 2)}));
			REQUIRE(run.apply({.kind = Do::Rename, .a = 2, .b = 1, .name = "f", .other = "g"}));
			if (flush) {
				disk.fail_flush(nth);
			} else {
				disk.fail_write(nth);
			}
			const Step s = fs.commit();
			if (flush && nth == 1) {
				CHECK_MSG(!s.done(), "a failed flush must end the commit");
			}
			if (s.done()) {
				continue; // the commit had fewer writes than that
			}
			gave_up++;
			CHECK(s.error == Error::Io);
			CHECK(fs.engine.read_only());
			u64 ino = 0;
			CHECK(fs.create(kRootIno, "more", kFile, ino).error == Error::ReadOnly);
			CHECK(!fs.events.lines.empty());
			// Whatever reached the disk: the volume is the transaction before, whole. A failed
			// superblock write may have left one slot, and then it is the new one, whole too.
			const std::vector<u8> image = disk.image();
			BlockSim after({.units = kUnits, .seed = 1}, image);
			Fs again(after);
			REQUIRE(again.mount().done());
			const auto old = differ(again, before);
			const auto now = differ(again, run.model);
			CHECK_MSG(!old || !now,
			          "after a failed commit the volume is neither the old nor the new state");
			REQUIRE(again.unmount().done());
			CHECK(check_image(after.image()).ok());
		}
	}
	CHECK(gave_up > 10);
}

// LLD-06.3 §8 `kfs.flip`: bits of a small volume flipped, one at a time. Each read gives the
// right data or an error, and with two copies no node is lost.
KTEST_CASE(kfs_engine, flip)
{
	BlockSim disk({.units = kUnits, .seed = 4});
	Model model(0);
	{
		Fs fs(disk);
		REQUIRE(fs.format().done());
		REQUIRE(fs.mount().done());
		Runner run(fs, nullptr);
		std::mt19937_64 rng(kt_.seed + 77);
		for (unsigned i = 0; i < 120; i++) {
			Do d = random_do(rng, run.model);
			if (d.kind != Do::Hold && d.kind != Do::Trim) {
				REQUIRE(run.apply(d));
			}
		}
		REQUIRE(fs.unmount().done());
		model = run.model;
	}
	const std::vector<u8> good = disk.image();
	// The units that are in use: those that differ from an empty disk.
	std::vector<u64> used;
	for (u64 unit = 0; unit < kUnits; unit++) {
		const u8* p = good.data() + unit * 512;
		if (std::any_of(p, p + 512, [](u8 b) { return b != 0; })) {
			used.push_back(unit);
		}
	}
	REQUIRE(used.size() > 200);
	std::mt19937_64 rng(kt_.seed + 5);
	unsigned errors = 0, healed = 0;
	for (unsigned i = 0; i < 400; i++) {
		std::vector<u8> image = good;
		const u64 unit = used[i * used.size() / 400];
		image[unit * 512 + rng() % 512] ^= u8(1u << (rng() % 8));
		BlockSim flipped({.units = kUnits, .seed = 2}, image);
		Fs fs(flipped);
		const Step mounted = fs.mount(true);
		REQUIRE(mounted.done()); // one flipped bit never takes the volume: there are two of all
		const auto diff = differ(fs, model, true);
		if (diff) {
			std::fprintf(stderr, "flip in unit %llu: %s\n", static_cast<unsigned long long>(unit),
			             diff->c_str());
		}
		CHECK_MSG(!diff, "a flipped bit gave other data");
		// Either a node's other copy was used, or a file's block answers with an error.
		const bool logged = !fs.events.lines.empty();
		healed += logged && fs.events.lines[0].find("first copy") != std::string::npos ? 1 : 0;
		errors +=
		    logged && fs.events.lines[0].find("checksum is wrong") != std::string::npos ? 1 : 0;
	}
	CHECK(healed > 5);
	CHECK(errors > 5);
}

// LLD-06.4 §8 `kfs.check`: faults planted in an image; each is found.
KTEST_CASE(kfs_engine, check_finds)
{
	BlockSim disk({.units = kUnits, .seed = 4});
	u64 file = 0;
	{
		Fs fs(disk);
		REQUIRE(fs.format().done());
		REQUIRE(fs.mount().done());
		REQUIRE(fs.create(kRootIno, "file", kFile, file).done());
		REQUIRE(fs.write(file, 0, pattern(100000, 5)).done());
		REQUIRE(fs.unmount().done());
	}
	const std::vector<u8> good = disk.image();
	REQUIRE(check_image(good).ok());
	Superblock sb{};
	std::memcpy(&sb, good.data() + slot_place(good.size(), 1), sizeof sb);
	Superblock other{};
	std::memcpy(&other, good.data(), sizeof other);
	if (other.txn > sb.txn) {
		sb = other;
	}
	const auto says = [](const CheckReport& r, const char* what) {
		return std::any_of(r.problems.begin(), r.problems.end(),
		                   [&](const std::string& p) { return p.find(what) != std::string::npos; });
	};
	{
		// One copy of the root of Root.
		std::vector<u8> image = good;
		image[sb.root.at[0] * 4096 + 100] ^= 1;
		CHECK(says(check_image(image), "copy 0 of the node"));
		image[sb.root.at[1] * 4096 + 100] ^= 1;
		CHECK(says(check_image(image), "no transaction is whole") ||
		      check_image(image).stepped_back);
	}
	{
		// A block of the file's data: found with --data only.
		std::vector<u8> image = good;
		bool flipped = false;
		const std::string start = pattern(100000, 5).substr(0, 512);
		for (u64 unit = 0; unit < kUnits && !flipped; unit += 8) {
			if (std::memcmp(image.data() + unit * 512, start.data(), 512) == 0) {
				image[unit * 512 + 7] ^= 0x40;
				flipped = true;
			}
		}
		REQUIRE(flipped);
		CHECK(check_image(image, false).ok());
		CHECK(says(check_image(image, true), "of its data is bad"));
	}
	{
		// A count in the superblock, with its checksum made right again.
		std::vector<u8> image = good;
		for (unsigned slot = 0; slot < 4; slot++) {
			Superblock s{};
			std::memcpy(&s, image.data() + slot_place(image.size(), slot), sizeof s);
			s.free -= 3;
			s.nodes += 1;
			super_sum(s, s.sum);
			std::memcpy(image.data() + slot_place(image.size(), slot), &s, sizeof s);
		}
		const CheckReport r = check_image(image);
		CHECK(says(r, "free blocks; there are"));
		CHECK(says(r, "nodes; there are"));
	}
	{
		// No superblock at all, and two of four.
		std::vector<u8> image = good;
		for (unsigned slot = 0; slot < 4; slot++) {
			std::memset(image.data() + slot_place(image.size(), slot), 0, 4096);
			if (slot == 1) {
				CHECK(check_image(image).ok()); // slots 2 and 3 are found from the size
			}
		}
		CHECK(says(check_image(image), "no valid superblock"));
	}
}
