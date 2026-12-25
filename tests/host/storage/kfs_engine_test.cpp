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

// LLD-06.4 §4.9: places that take no write. Everything goes somewhere else, and nothing of it is
// seen but for the log; a disk that takes nothing at all ends the commit.
KTEST_CASE(kfs_engine, worn_places)
{
	u64 moved = 0;
	for (u64 round = 0; round < 8; round++) {
		BlockSim disk({.units = kUnits, .seed = kt_.seed + round});
		Fs fs(disk);
		REQUIRE(fs.format({.single = round % 2 == 1}).done());
		REQUIRE(fs.mount().done());
		std::mt19937_64 rng(kt_.seed * 100 + round);
		REQUIRE(fs.commit().done());
		// Where the next nodes and the next contents go, and some more.
		for (const auto& [at, blocks] : fs.engine.tree_free().runs()) {
			if (blocks > 64) {
				disk.spoil((at + 1 + rng() % 24) * 8, 8 * (1 + rng() % 3));
				disk.spoil((at + 40 + rng() % 1000) * 8, 8);
			}
		}
		Runner run(fs, nullptr);
		for (unsigned step = 0; step < 300; step++) {
			const Do d = random_do(rng, run.model);
			if (round >= 4 && step % 3 == 0 && !fs.engine.committing()) {
				// Operations go on while the commit waits for the disk.
				fs.engine.request_commit();
				(void)fs.engine.commit_step();
			} else if (round >= 4 && fs.engine.committing()) {
				fs.engine.pump();
				(void)fs.engine.commit_step();
			}
			const bool good = run.apply(d);
			if (!good) {
				std::fprintf(stderr, "round %llu step %u: %s %s\n",
				             static_cast<unsigned long long>(round), step, d.text().c_str(),
				             run.wrong.c_str());
				for (const std::string& line : fs.events.lines) {
					std::fprintf(stderr, "  %s\n", line.c_str());
				}
			}
			CHECK_MSG(good && !fs.engine.read_only(), "a bad place ended the volume");
			if (!good) {
				return;
			}
		}
		REQUIRE(fs.settle().done());
		REQUIRE(fs.commit().done());
		moved += fs.events.lines.size();
		const CheckReport report = check_image(disk.image());
		CHECK_MSG(report.ok(), "after writes that failed");
		for (const u64 ino : std::set<u64>(run.model.open)) {
			REQUIRE(run.apply({.kind = Do::Release, .a = ino}));
		}
		REQUIRE(fs.unmount().done());
		Fs again(disk);
		REQUIRE(again.mount().done());
		const auto diff = differ(again, run.model);
		if (diff) {
			std::fprintf(stderr, "round %llu: %s\n", static_cast<unsigned long long>(round),
			             diff->c_str());
		}
		CHECK(!diff);
	}
	CHECK(moved > 8);
	// Nowhere.
	BlockSim disk({.units = kUnits, .seed = 3});
	Fs fs(disk);
	REQUIRE(fs.format().done());
	REQUIRE(fs.mount().done());
	REQUIRE(fs.commit().done());
	const std::vector<u8> before = disk.image();
	disk.spoil(128, kUnits - 2048);
	u64 ino = 0;
	REQUIRE(fs.create(kRootIno, "x", kFile, ino).done());
	CHECK(fs.commit().error == Error::Io && fs.engine.read_only());
	CHECK(check_image(disk.image()).txn == check_image(before).txn);
}

// A node whose first copy is bad is read from the second, and the next commit writes both.
KTEST_CASE(kfs_engine, heal)
{
	BlockSim disk({.units = kUnits, .seed = 14});
	Model model(0);
	{
		Fs fs(disk);
		REQUIRE(fs.format({.node_shift = 12}).done());
		REQUIRE(fs.mount().done());
		Runner run(fs, nullptr);
		for (unsigned i = 0; i < 200; i++) {
			REQUIRE(run.apply({.kind = Do::File, .a = 1, .name = "f" + std::to_string(i)}));
			REQUIRE(run.apply({.kind = Do::Write, .a = 2 + i, .data = filler(9000, i)}));
		}
		REQUIRE(fs.unmount().done());
		model = run.model;
	}
	std::vector<BlockUse> uses;
	(void)check_volume(
	    [&](u64 at, std::span<u8> to) {
		    std::memcpy(to.data(), disk.image().data() + at, to.size());
		    return true;
	    },
	    disk.image().size(), {.uses = &uses});
	unsigned spoiled = 0;
	for (const BlockUse& u : uses) {
		if (u.ino == 0 && u.copy == 0) {
			disk.image()[u.at * 4096 + 99] ^= 1;
			spoiled++;
		}
	}
	REQUIRE(spoiled > 20);
	Fs fs(disk);
	REQUIRE(fs.mount().done());
	CHECK(!differ(fs, model)); // reads the Nodes tree, and the mount read Root and Space
	REQUIRE(fs.settle().done());
	REQUIRE(fs.commit().done());
	fs.engine.scrub_start();
	for (bool more = true; more;) {
		REQUIRE(fs.run([&] { return fs.engine.scrub_step(more); }).done());
	}
	const Engine::ScrubStat stat = fs.engine.scrub_stat();
	// What nobody has read, the leaves of the indexes, is the scrub's.
	CHECK_MSG(stat.lost == 0 && stat.healed * 2 < spoiled, "what was read was not written again");
	CHECK(!differ(fs, model));
	REQUIRE(fs.unmount().done());
	CHECK(check_image(disk.image()).ok());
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

// LLD-06.4 §4.10: a large file goes in steps of 1,024 extents, each an operation of its own. The
// volume is whole after a commit between any two of them, also for a mount that finds the rest.
KTEST_CASE(kfs_engine, bury_steps)
{
	BlockSim disk({.units = kUnits, .seed = 6});
	constexpr u64 kExtents = 3500;
	u64 ino = 0, free_before = 0;
	{
		Fs fs(disk);
		REQUIRE(fs.format().done());
		REQUIRE(fs.mount().done());
		REQUIRE(fs.commit().done());
		REQUIRE(fs.create(kRootIno, "holes", kFile, ino).done());
		for (u64 i = 0; i < kExtents; i++) { // every other block: each is an extent
			REQUIRE(fs.write(ino, i * 2 * 4096, "block").done());
		}
		REQUIRE(fs.commit().done());
		Inode n{};
		REQUIRE(fs.run([&] { return fs.engine.stat(ino, n); }).done());
		REQUIRE(n.extents == kExtents);
		free_before = fs.engine.info().free_blocks;
		REQUIRE(fs.run([&] { return fs.engine.remove(kRootIno, "holes"); }).done());
		bool more = false;
		REQUIRE(fs.run([&] { return fs.engine.background_step(more); }).done());
		CHECK(more);
		REQUIRE(fs.run([&] { return fs.engine.stat(ino, n); }).done());
		CHECK(n.extents == kExtents - 1024);
		REQUIRE(fs.commit().done());
		CHECK(check_image(snapshot(disk)).ok());
	}
	// As after a power cut: the next mount buries the rest.
	BlockSim again({.units = kUnits, .seed = 7}, snapshot(disk));
	Fs fs(again);
	REQUIRE(fs.mount().done());
	unsigned steps = 0;
	for (bool more = true; more; steps++) {
		REQUIRE(steps < 10);
		REQUIRE(fs.run([&] { return fs.engine.background_step(more); }).done());
		REQUIRE(fs.commit().done());
		const CheckReport report = check_image(snapshot(again));
		CHECK_MSG(report.ok(), report.ok() ? "" : report.problems[0].c_str());
	}
	CHECK(steps == 4); // two of 1,024, the rest, and one that finds nothing
	Inode n{};
	CHECK(!fs.run([&] { return fs.engine.stat(ino, n); }).done());
	CHECK(fs.engine.info().free_blocks > free_before + kExtents - 100);
	REQUIRE(fs.unmount().done());
}

// A truncation of a file in many pieces: the size at once, the pieces in steps; after a power cut
// in the middle the next mount goes on. If the file grows again before that, what it had is not
// there any more (control `cut-late`).
KTEST_CASE(kfs_engine, cut_steps)
{
	BlockSim disk({.units = kUnits, .seed = 8});
	constexpr u64 kExtents = 3500;
	u64 ino = 0;
	Inode n{};
	Fs fs(disk);
	REQUIRE(fs.format().done());
	REQUIRE(fs.mount().done());
	REQUIRE(fs.create(kRootIno, "holes", kFile, ino).done());
	for (u64 i = 0; i < kExtents; i++) {
		REQUIRE(fs.write(ino, i * 2 * 4096, "block").done());
	}
	REQUIRE(fs.commit().done());
	const u64 free_before = fs.engine.info().free_blocks;
	fs.engine.hold(ino); // it is open, as it is when somebody cuts it
	REQUIRE(fs.run([&] { return fs.engine.set_size(ino, 4098); }).done());
	REQUIRE(fs.run([&] { return fs.engine.stat(ino, n); }).done());
	CHECK(n.size == 4098 && n.extents == kExtents - 1024 && (n.flags & kInodeCut) != 0);
	REQUIRE(fs.commit().done());
	CHECK(check_image(snapshot(disk)).ok());
	{
		BlockSim again({.units = kUnits, .seed = 9}, snapshot(disk));
		Fs other(again);
		REQUIRE(other.mount().done());
		REQUIRE(other.settle().done());
		REQUIRE(other.commit().done());
		REQUIRE(other.run([&] { return other.engine.stat(ino, n); }).done());
		CHECK(n.size == 4098 && n.extents == 1 && n.allocated == 1 && (n.flags & kInodeCut) == 0);
		const CheckReport report = check_image(snapshot(again));
		CHECK_MSG(report.ok(), "after the rest was cut");
		REQUIRE(other.unmount().done());
	}
	// It grows at once: by its size, by a write far behind.
	REQUIRE(fs.run([&] { return fs.engine.set_size(ino, 100'000); }).done());
	std::string got;
	REQUIRE(fs.read_all(ino, got).done());
	std::string want(100'000, '\0');
	want.replace(0, 5, "block");
	CHECK_MSG(got == want, "what was cut off is there again");
	fs.engine.release(ino);
	REQUIRE(fs.settle().done());
	REQUIRE(fs.commit().done());
	REQUIRE(fs.commit().done());
	REQUIRE(fs.commit().done());
	CHECK(check_image(snapshot(disk)).ok());
	REQUIRE(fs.run([&] { return fs.engine.stat(ino, n); }).done());
	CHECK(n.extents == 1 && fs.engine.info().free_blocks > free_before);
	REQUIRE(fs.unmount().done());
}

// PREALLOCATE: the room is there and stays there when the volume is full; a write into it goes
// where it is, once; what nobody wrote is zero.
KTEST_CASE(kfs_engine, preallocate)
{
	constexpr u64 kBlockSize = 4096, kRoom = 2000;
	BlockSim disk({.units = kUnits, .seed = 11});
	Fs fs(disk);
	REQUIRE(fs.format().done());
	REQUIRE(fs.mount().done());
	u64 ino = 0, other = 0;
	Inode n{};
	REQUIRE(fs.create(kRootIno, "kept", kFile, ino).done());
	REQUIRE(fs.create(kRootIno, "rest", kFile, other).done());
	REQUIRE(fs.write(ino, 0, "in the tree").done());
	REQUIRE(
	    fs.run([&] { return fs.engine.preallocate(ino, 100, kRoom * kBlockSize - 100); }).done());
	REQUIRE(fs.run([&] { return fs.engine.stat(ino, n); }).done());
	CHECK(n.size == kRoom * kBlockSize && n.allocated == kRoom && n.extents <= 2);
	CHECK(fs.run([&] { return fs.engine.preallocate(ino, 0, 0); }).error == Error::BadValue);
	CHECK(fs.run([&] { return fs.engine.preallocate(ino, 0, u64{1} << 40); }).error == Error::Full);
	CHECK(fs.run([&] { return fs.engine.preallocate(kRootIno, 0, 1); }).error == Error::IsDir);
	REQUIRE(fs.commit().done());
	CHECK(check_image(snapshot(disk)).ok());
	// Nothing is left.
	u64 at = 0;
	for (const std::string& piece : {filler(kMiB, 3), filler(kBlockSize, 4)}) {
		for (unsigned tries = 0; tries < 6;) {
			const Step s = fs.write(other, at, piece);
			if (s.error == Error::Full) {
				REQUIRE(fs.commit().done());
				tries++;
				continue;
			}
			REQUIRE(s.done());
			at += piece.size();
		}
	}
	std::string want(kRoom * kBlockSize, '\0');
	want.replace(0, 11, "in the tree");
	const std::string all = filler(1500 * kBlockSize, 5);
	for (u64 done = 0; done < all.size(); done += 300 * kBlockSize) {
		REQUIRE(fs.write(ino, done + 5000, std::string_view(all).substr(done, 300 * kBlockSize))
		            .done());
	}
	want.replace(5000, all.size(), all);
	REQUIRE(fs.commit().done());
	REQUIRE(fs.run([&] { return fs.engine.stat(ino, n); }).done());
	CHECK_MSG(n.allocated == kRoom, "a write into kept room took other room");
	std::string got;
	REQUIRE(fs.read_all(ino, got).done());
	CHECK(got == want);
	const CheckReport report = check_image(snapshot(disk));
	CHECK_MSG(report.ok(), "after writing into it");
	REQUIRE(fs.unmount().done());
	Fs again(disk);
	REQUIRE(again.mount().done());
	REQUIRE(again.read_all(ino, got).done());
	CHECK(got == want);
	REQUIRE(again.unmount().done());
}

// LLD-06.4 §4.7: files stay together with their directory, directories apart from each other, and
// a file that was given its size gets one piece.
KTEST_CASE(kfs_engine, groups)
{
	constexpr u64 kUnits3 = u64{3} * 128 * kMiB / 512; // three groups
	BlockSim disk({.units = kUnits3, .seed = 12});
	Fs fs(disk);
	REQUIRE(fs.format().done());
	REQUIRE(fs.mount().done());
	std::set<u64> groups;
	for (unsigned d = 0; d < 3; d++) {
		u64 dir = 0, first = 0, second = 0;
		const std::string name = "d" + std::to_string(d);
		REQUIRE(fs.create(kRootIno, name, kDir, dir).done());
		REQUIRE(fs.create(dir, "a", kFile, first).done());
		REQUIRE(fs.create(dir, "b", kFile, second).done());
		REQUIRE(fs.run([&] { return fs.engine.set_size(first, 20 * kMiB); }).done());
		for (u64 at = 0; at < 20; at++) {
			REQUIRE(fs.write(first, at * kMiB, filler(kMiB, at)).done());
			REQUIRE(fs.write(second, at * 8192, filler(8192, at)).done());
			if (at % 4 == 3) {
				REQUIRE(fs.commit().done());
			}
		}
		Inode n{}, m{}, p{};
		REQUIRE(fs.run([&] { return fs.engine.stat(first, n); }).done());
		REQUIRE(fs.run([&] { return fs.engine.stat(second, m); }).done());
		REQUIRE(fs.run([&] { return fs.engine.stat(dir, p); }).done());
		CHECK(n.group == p.group && m.group == p.group);
		CHECK_MSG(!groups.contains(p.group), "a new directory where there is less room");
		groups.insert(p.group);
		CHECK(n.extents <= 26);
	}
	std::vector<BlockUse> uses;
	const std::vector<u8>& image = disk.image();
	const CheckReport report = check_volume(
	    [&](u64 at, std::span<u8> to) {
		    std::memcpy(to.data(), image.data() + at, to.size());
		    return true;
	    },
	    image.size(), {.uses = &uses});
	CHECK(report.ok());
	u64 there = 0, elsewhere = 0;
	for (const BlockUse& u : uses) {
		if (u.ino != 0) {
			Inode n{};
			REQUIRE(fs.run([&] { return fs.engine.stat(u.ino, n); }).done());
			(u.at >> 15 == n.group ? there : elsewhere) += u.blocks;
		}
	}
	CHECK(there > 15000 && elsewhere == 0);
	REQUIRE(fs.unmount().done());
}

// Attributes above 64 KiB are in extents: written in parts, read in parts and back from the disk,
// changed in the middle, cut to nothing, buried with their node.
KTEST_CASE(kfs_engine, long_attributes)
{
	BlockSim disk({.units = kUnits, .seed = 13});
	Fs fs(disk);
	REQUIRE(fs.format().done());
	REQUIRE(fs.mount().done());
	REQUIRE(fs.run([&] { return fs.engine.create_index("test:tag", kTypeString); }).done());
	u64 ino = 0;
	REQUIRE(fs.create(kRootIno, "photo", kFile, ino).done());
	REQUIRE(fs.commit().done());
	REQUIRE(fs.commit().done());
	REQUIRE(fs.commit().done());
	const u64 free_before = fs.engine.info().free_blocks;
	std::string want = filler(5 * kMiB + 777, 21);
	for (u64 at = 0; at < want.size(); at += 50'000) {
		const std::string_view part = std::string_view(want).substr(at, 50'000);
		REQUIRE(fs.run([&] {
			          return fs.engine.attr_write(ino, "test:tag", kTypeString, at,
					                              K(std::string(part)), false);
		          }).done());
	}
	want.replace(1'000'001, 9'000, filler(9'000, 22));
	const std::string middle = want.substr(1'000'001, 9'000);
	REQUIRE(fs.run([&] {
		          return fs.engine.attr_write(ino, "test:tag", kTypeString, 1'000'001, K(middle),
				                              false);
	          }).done());
	u32 type = 0;
	std::string got;
	REQUIRE(fs.run([&] { return fs.engine.get_attr(ino, "test:tag", type, got); }).done());
	CHECK(got == want && type == kTypeString); // some of it is still on its way
	REQUIRE(fs.commit().done());
	const CheckReport report = check_image(snapshot(disk));
	CHECK_MSG(report.ok(), "with a long attribute");
	REQUIRE(fs.unmount().done());
	{
		Fs again(disk);
		REQUIRE(again.mount().done());
		u64 size = 0;
		std::size_t n = 0;
		std::vector<u8> part(10'000);
		REQUIRE(again
		            .run([&] {
			            return again.engine.attr_read(ino, "test:tag", 2'000'003, part, type, size,
						                              n);
		            })
		            .done());
		CHECK(n == part.size() && size == want.size());
		CHECK(std::memcmp(part.data(), want.data() + 2'000'003, n) == 0);
		REQUIRE(
		    again.run([&] { return again.engine.get_attr(ino, "test:tag", type, got); }).done());
		CHECK(got == want);
		CHECK(again
		          .run([&] {
			          return again.engine.attr_write(ino, "test:tag", kTypeString, 64 * kMiB,
					                                 K("x"), false);
		          })
		          .error == Error::Full);
		// Short again: back in the tree; and long again, and away with the node.
		REQUIRE(
		    again.run([&] { return again.engine.set_attr(ino, "test:tag", kTypeString, K("red")); })
		        .done());
		REQUIRE(again.commit().done());
		CHECK(check_image(snapshot(disk)).ok());
		REQUIRE(
		    again.run([&] { return again.engine.set_attr(ino, "test:tag", kTypeString, K(want)); })
		        .done());
		REQUIRE(again.commit().done());
		REQUIRE(again.run([&] { return again.engine.remove(kRootIno, "photo"); }).done());
		REQUIRE(again.commit().done());
		CHECK(check_image(snapshot(disk)).ok());
		REQUIRE(again.settle().done());
		for (unsigned i = 0; i < 3; i++) {
			u64 other = 0;
			REQUIRE(again.create(kRootIno, "f" + std::to_string(i), kFile, other).done());
			REQUIRE(again.commit().done());
		}
		CHECK(check_image(snapshot(disk)).ok());
		CHECK(again.engine.info().free_blocks + 64 > free_before);
		REQUIRE(again.unmount().done());
	}
}

// LLD-06.4 §8 `kfs.scrub`: 100 blocks spoiled. Every one is found: a block of data with its file
// and its place in it, a copy of a node by the copy; and the nodes are whole again afterwards.
KTEST_CASE(kfs_engine, scrub)
{
	BlockSim disk({.units = kUnits, .seed = 4});
	Model model(0);
	{
		Fs fs(disk);
		REQUIRE(fs.format({.node_shift = 12}).done()); // small nodes: many of them
		REQUIRE(fs.mount().done());
		Runner run(fs, nullptr);
		std::mt19937_64 rng(kt_.seed + 91);
		for (unsigned i = 0; i < 400; i++) {
			Do d = random_do(rng, run.model);
			if (d.kind != Do::Hold && d.kind != Do::Trim) {
				REQUIRE(run.apply(d));
			}
		}
		// Files that are sure to have blocks of their own.
		for (unsigned i = 0; i < 6; i++) {
			u64 ino = 0;
			REQUIRE(fs.create(kRootIno, "scrubbed" + std::to_string(i), kFile, ino).done());
			REQUIRE(fs.write(ino, 0, pattern(300000 + i * 4096, int(i) + 1)).done());
		}
		REQUIRE(fs.unmount().done());
	}
	std::vector<u8> image = disk.image();
	std::vector<BlockUse> uses;
	{
		const std::vector<u8>& good = image;
		const CheckReport report = check_volume(
		    [&](u64 offset, std::span<u8> to) {
			    std::memcpy(to.data(), good.data() + offset, to.size());
			    return true;
		    },
		    good.size(), {.data = true, .uses = &uses});
		REQUIRE(report.ok());
	}
	// 100 blocks: of each node at most one copy, so that none is lost; of the data any.
	std::vector<const BlockUse*> of_nodes, of_data;
	for (const BlockUse& u : uses) {
		(u.tree != 0 ? of_nodes : u.written ? of_data : of_nodes).push_back(&u);
	}
	std::erase_if(of_nodes, [](const BlockUse* u) { return u->tree == 0; });
	REQUIRE(of_nodes.size() >= 40 && of_data.size() >= 6);
	std::mt19937_64 rng(kt_.seed + 3);
	std::set<u64> spoiled, nodes_hit;
	std::set<std::pair<u64, u64>> data_hit; // ino, offset
	std::set<u64> trees_hit;
	const auto spoil = [&](u64 block) {
		image[block * 4096 + rng() % 4096] ^= u8(1U << (rng() % 8));
		spoiled.insert(block);
	};
	// One copy of the root of each of Root, Space and Nodes for sure, the second copy of one.
	for (const u64 tree : {u64{kTreeRoot}, u64{kTreeSpace}, u64{kTreeNodes}}) {
		for (const BlockUse* u : of_nodes) {
			if (u->tree == tree && u->copy == (tree == kTreeSpace ? 1U : 0U) &&
			    nodes_hit.insert(u->node).second) {
				spoil(u->at + rng() % u->blocks);
				trees_hit.insert(tree);
				break;
			}
		}
	}
	REQUIRE(trees_hit.size() == 3);
	// 50 nodes, or half of them (each has two copies) if there are fewer; the rest is data.
	const std::size_t most = std::min<std::size_t>(50, of_nodes.size() / 4);
	while (nodes_hit.size() < most) {
		const BlockUse* u = of_nodes[rng() % of_nodes.size()];
		if (nodes_hit.insert(u->node).second) {
			spoil(u->at + rng() % u->blocks);
		}
	}
	while (spoiled.size() < 100) {
		const BlockUse* u = of_data[rng() % of_data.size()];
		const u64 b = rng() % u->blocks;
		if (spoiled.insert(u->at + b).second) {
			spoiled.erase(u->at + b);
			spoil(u->at + b);
			data_hit.insert({u->ino, (u->first + b) * 4096});
		}
	}
	const std::size_t second_copies =
	    std::size_t(std::count_if(of_nodes.begin(), of_nodes.end(), [&](const BlockUse* u) {
		    return u->copy == 1 && spoiled.lower_bound(u->at) != spoiled.end() &&
			       *spoiled.lower_bound(u->at) < u->at + u->blocks;
	    }));
	REQUIRE(second_copies >= 5); // else the control would have nothing to miss

	BlockSim bad({.units = kUnits, .seed = 2}, image);
	{
		Fs fs(bad);
		REQUIRE(fs.mount().done());
		CHECK(!fs.engine.scrub_stat().running);
		fs.engine.scrub_start();
		u64 steps = 0;
		for (bool more = true; more; steps++) {
			REQUIRE(fs.run([&] { return fs.engine.scrub_step(more); }).done());
			REQUIRE(steps < 1000000);
		}
		const Engine::ScrubStat stat = fs.engine.scrub_stat();
		CHECK(!stat.running);
		CHECK(stat.healed == nodes_hit.size());
		CHECK(stat.lost == 0);
		CHECK(stat.bad == data_hit.size());
		CHECK(stat.nodes * 2 == of_nodes.size());
		std::set<std::pair<u64, u64>> found;
		for (const Engine::ScrubBad& b : fs.engine.scrub_bad()) {
			CHECK(found.insert({b.ino, b.offset}).second);
		}
		CHECK(found == data_hit);
		// What it found is written again by the next commit.
		REQUIRE(fs.commit().done());
		REQUIRE(fs.unmount().done());
	}
	{
		// The nodes are whole: only the data is still bad, and nothing else is wrong.
		const std::vector<u8> after = bad.image();
		const CheckReport report = check_image(after, true);
		std::size_t bad_data = 0;
		for (const std::string& p : report.problems) {
			const bool data = p.find("of its data is bad") != std::string::npos;
			bad_data += data ? 1 : 0;
			CHECK_MSG(data, p.c_str());
		}
		CHECK(bad_data == data_hit.size());
	}
	{
		// A pass that is cut short goes on after the next mount, and not from the beginning.
		BlockSim again({.units = kUnits, .seed = 2}, disk.image());
		u64 first_pass = 0, at = 0;
		{
			Fs fs(again);
			REQUIRE(fs.mount().done());
			fs.engine.scrub_start();
			bool more = true;
			while (more && fs.engine.scrub_stat().blocks < 200) {
				REQUIRE(fs.run([&] { return fs.engine.scrub_step(more); }).done());
			}
			REQUIRE(more);
			first_pass = fs.engine.scrub_stat().blocks;
			u64 ino = 0;
			REQUIRE(fs.create(kRootIno, "meanwhile", kFile, ino).done());
			REQUIRE(fs.unmount().done());
		}
		Fs fs(again);
		REQUIRE(fs.mount().done());
		CHECK(fs.engine.scrub_stat().running);
		for (bool more = true; more;) {
			REQUIRE(fs.run([&] { return fs.engine.scrub_step(more); }).done());
		}
		at = fs.engine.scrub_stat().blocks;
		u64 all = 0;
		for (const BlockUse* u : of_data) {
			all += u->blocks;
		}
		CHECK(at < all && at + first_pass + u64{2} * 64 >= all);
		CHECK(fs.engine.scrub_bad().empty());
		REQUIRE(fs.unmount().done());
	}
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
