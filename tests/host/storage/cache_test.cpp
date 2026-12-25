// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.8 §8: the page cache under KFS's engine, with a kernel that ends the test at a touch of
// a page that is not there.
#include "fake_pages.hpp"
#include "harness.hpp"

#include <cstdlib>
#include <kaos/kfs/cache_pages.hpp>
#include <kaos/ktest/ktest.hpp>
#include <memory>
#include <random>

using namespace kaos::kfs;
using namespace kaos::test;
namespace fss = kaos::fsserver;

namespace {

constexpr u64 kUnits = 96 * kMiB / 512;
constexpr u32 kFile = kModeFile | 0644;
constexpr u64 kBlock = 4096;

// An engine with the cache as its page store. The disk outlives it, as a restart's does.
struct Cached {
	TestClock clock;
	TestEvents events;
	FakePages kernel;
	fss::PageCache cache;
	CachePages pages;
	Engine engine;
	BlockSim& disk;

	explicit Cached(BlockSim& d, const fss::CacheOptions& o = {})
	    : cache(kernel, o), pages(cache), engine(d, pages, clock, events), disk(d)
	{
		pages.use(engine);
	}
	template <class F> Step run(F&& step) { return drive(engine, disk, step); }
	Step mount()
	{
		return run([&] { return engine.mount({}); });
	}
	Step commit()
	{
		std::vector<u64> stored, ended;
		cache.collect(stored, ended);
		engine.request_commit();
		return run([&] { return engine.commit_step(); });
	}
	Step create(const char* name, u64& ino)
	{
		return run([&] { return engine.create(kRootIno, name, kFile, {}, ino); });
	}
	Step write(u64 ino, u64 offset, const std::string& data)
	{
		const Step s = run([&] {
			return engine.write(ino, offset,
			                    {reinterpret_cast<const u8*>(data.data()), data.size()});
		});
		cache.balance();
		return s;
	}
	Step resize(u64 ino, u64 size)
	{
		const Step s = run([&] { return engine.set_size(ino, size); });
		cache.balance();
		return s;
	}
	std::string read(u64 ino, u64 offset, std::size_t length)
	{
		std::string out(length, '\x7f');
		std::size_t got = 0;
		const Step s = run([&] {
			return engine.read(ino, offset, {reinterpret_cast<u8*>(out.data()), out.size()}, got);
		});
		out.resize(s.done() ? got : 0);
		cache.balance();
		return out;
	}
	u64 size(u64 ino)
	{
		Inode n{};
		return run([&] { return engine.stat(ino, n); }).done() ? n.size : 0;
	}
	// MAP as the server does it: the memory of the segment with the page, for writing.
	FakePages::Memory* map(u64 ino, u64 page)
	{
		if (!run([&] { return engine.outline(ino); }).done()) {
			return nullptr;
		}
		const u64 bytes = size(ino), blocks = (bytes + kBlock - 1) / kBlock;
		if (!cache.unstable(ino)) {
			if (!engine.room_for_mapped(blocks)) {
				return nullptr;
			}
		}
		u64 first = 0, pages_there = 0;
		const u64 memory = cache.memory(ino, page, bytes, true, first, pages_there);
		return memory != 0 ? &kernel.at(memory) : nullptr;
	}
	// A fault: what the pager does for a page of the file.
	bool fault(u64 ino, u64 page)
	{
		const Step s = run([&] { return engine.page_in(ino, page & ~u64{15}, 16); });
		return s.done();
	}
};

std::string pattern(std::size_t n, u64 seed)
{
	std::string s(n, '\0');
	for (std::size_t i = 0; i < n; i++) {
		s[i] = char('A' + (i * 11 + seed * 7 + i / 4096) % 26);
	}
	return s;
}

} // namespace

KTEST_CASE(cache, segments)
{
	BlockSim disk({.units = kUnits, .seed = kt_.seed + 1});
	{
		Fs fs(disk);
		REQUIRE(fs.format().done());
	}
	Cached c(disk, {.budget = 4096, .windows = 4});
	REQUIRE(c.mount().done());
	u64 ino = 0;
	REQUIRE(c.create("big", ino).done());
	// Over each border of §4.1, and far from the others.
	const u64 borders[] = {2 * kMiB, 1024 * kMiB, 1024 * kMiB + u64{512} * 1024 * kMiB};
	std::map<u64, std::string> wrote;
	for (const u64 b : borders) {
		wrote[b - 5000] = pattern(10000, b);
		REQUIRE(c.write(ino, b - 5000, wrote[b - 5000]).done());
	}
	for (const auto& [at, text] : wrote) {
		CHECK(c.read(ino, at, text.size()) == text);
	}
	CHECK(c.read(ino, 5 * kMiB, 100) == std::string(100, '\0')); // a hole
	CHECK(c.kernel.memories() == 4);
	CHECK(c.cache.counters().windows >= 6); // six chunks through four windows
	// The pager badge's value says which file and which segment (§3).
	u64 from = 0, there = 0;
	const u64 size = c.size(ino);
	const u64 m0 = c.cache.memory(ino, 0, size, false, from, there);
	CHECK(from == 0 && there == 512);
	const u64 m2 = c.cache.memory(ino, borders[1] / kBlock, size, false, from, there);
	REQUIRE(m0 != 0 && m2 != 0 && m0 != m2);
	CHECK(from == fss::kSegment2 && there == fss::kSegmentPages);
	FakePages::Memory* const first = &c.kernel.at(m0);
	FakePages::Memory* const third = &c.kernel.at(m2);
	u64 found = 0, page = 1;
	CHECK(c.cache.find(first->value, found, page) && found == ino && page == 0);
	CHECK(c.cache.find(third->value, found, page) && found == ino && page == fss::kSegment2);
	CHECK((first->value & 3) == 0 && (third->value & 3) == 2 && first->value >> 32 == 1);
	CHECK(!c.cache.find(first->value + (u64{1} << 32), found, page)); // of another start
	REQUIRE(c.commit().done());
	for (const auto& [at, text] : wrote) {
		CHECK(c.read(ino, at, text.size()) == text);
	}
}

// 10^6 with KAOS_CACHE_FULL: random reads, writes, truncations, discards, faults and stores
// through a mapping, against the contents as they should be.
KTEST_CASE(cache, touch)
{
	BlockSim disk({.units = kUnits, .seed = kt_.seed + 2});
	{
		Fs fs(disk);
		REQUIRE(fs.format().done());
	}
	std::mt19937_64 rng(kt_.seed + 3);
	const auto pick = [&](u64 n) { return n == 0 ? 0 : rng() % n; };
	constexpr unsigned kFiles = 6;
	constexpr u64 kMost = 3 * kMiB;
	std::string model[kFiles];
	u64 inos[kFiles] = {};
	const fss::CacheOptions options{.budget = 700, .windows = 3, .files_kept = 3};
	auto c = std::make_unique<Cached>(disk, options);
	REQUIRE(c->mount().done());
	for (unsigned i = 0; i < kFiles; i++) {
		REQUIRE(c->create(("f" + std::to_string(i)).c_str(), inos[i]).done());
	}
	// NOLINTNEXTLINE(concurrency-mt-unsafe)
	const u64 rounds = std::getenv("KAOS_CACHE_FULL") != nullptr ? 1'000'000 : 12'000;
	bool good = true;
	for (u64 round = 0; round < rounds && good; round++) {
		const unsigned f = unsigned(pick(kFiles));
		std::string& m = model[f];
		const u64 what = pick(100);
		if (what < 30) {
			const u64 at = pick(2) != 0 ? pick(m.size() + 1) : pick(kMost);
			const std::string data = pattern(1 + pick(pick(4) == 0 ? 70000 : 6000), round);
			REQUIRE(c->write(inos[f], at, data).done());
			if (m.size() < at + data.size()) {
				m.resize(at + data.size(), '\0');
			}
			m.replace(at, data.size(), data);
		} else if (what < 60) {
			const u64 at = pick(m.size() + 1), n = pick(40000);
			const std::string got = c->read(inos[f], at, n);
			good = got == m.substr(at, n);
			CHECK_MSG(good, "a read gave other bytes than were written");
		} else if (what < 68) {
			const u64 size = pick(4) == 0 ? 0 : pick(m.size() + 20000);
			REQUIRE(c->resize(inos[f], size).done());
			m.resize(size, '\0');
		} else if (what < 76) {
			(void)c->cache.trim(pick(600), pick(2) != 0);
		} else if (what < 90) {
			// A program with the file's first segment: a load or a store, after a fault if
			// the page is not there.
			if (m.empty()) {
				continue;
			}
			FakePages::Memory* const memory = c->map(inos[f], 0);
			REQUIRE(memory != nullptr);
			memory->others = 1;
			const u64 at = pick(std::min<u64>(m.size(), 2 * kMiB)), page = at / kBlock;
			uint8_t byte = 0;
			if (!FakePages::load(*memory, page, at % kBlock, byte)) {
				REQUIRE(c->fault(inos[f], page));
				REQUIRE(FakePages::load(*memory, page, at % kBlock, byte));
			}
			good = byte == uint8_t(m[at]);
			CHECK_MSG(good, "a mapping shows other bytes than were written");
			if (pick(2) != 0) {
				const auto value = uint8_t('a' + pick(26));
				REQUIRE(FakePages::store(*memory, page, at % kBlock, value));
				m[at] = char(value);
			}
		} else if (what < 94) {
			// The program ends: its mappings go, and the next commit finds that out.
			for (unsigned i = 0; i < kFiles; i++) {
				if (FakePages::Memory* const memory =
				        c->cache.mapped(inos[i]) ? c->map(inos[i], 0) : nullptr;
				    memory != nullptr) {
					memory->others = 0;
				}
			}
		} else if (what < 99) {
			REQUIRE(c->commit().done());
			c->cache.balance();
		} else {
			// The server starts again: what was committed is all there is.
			REQUIRE(c->commit().done());
			c = std::make_unique<Cached>(disk, options);
			REQUIRE(c->mount().done());
		}
	}
	for (unsigned i = 0; i < kFiles && good; i++) {
		CHECK(c->size(inos[i]) == model[i].size());
		CHECK_MSG(c->read(inos[i], 0, model[i].size()) == model[i], "a file at the end");
	}
	CHECK(!c->cache.broken());
}

// §4.4: written pages are dirty to the server alone. Pressed for memory, it keeps them.
KTEST_CASE(cache, supplied_dirty)
{
	BlockSim disk({.units = kUnits, .seed = kt_.seed + 4});
	{
		Fs fs(disk);
		REQUIRE(fs.format().done());
	}
	Cached c(disk);
	REQUIRE(c.mount().done());
	u64 ino = 0;
	REQUIRE(c.create("whole", ino).done());
	const std::string data = pattern(64 * kBlock, 5);
	REQUIRE(c.write(ino, 0, data).done());
	CHECK(c.cache.dirty() == 64 && c.cache.pages() == 64);
	CHECK(c.cache.trim(1000, true) == 0);
	CHECK_MSG(c.read(ino, 0, data.size()) == data, "dirty pages went under pressure");
	REQUIRE(c.commit().done());
	CHECK(c.cache.dirty() == 0);
	CHECK(c.cache.trim(1000, true) == 64 && c.cache.pages() == 0);
	CHECK(c.read(ino, 0, data.size()) == data); // from the disk
	// No memory for a page: clean ones go, and it is tried once more.
	(void)c.read(ino, 0, 8 * kBlock);
	(void)c.cache.trim(1000, true);
	c.kernel.fail_supplies = 1;
	CHECK(c.read(ino, 0, data.size()) == data && !c.cache.broken());
}

// §4.5: a store through a mapping at each point of a commit is on the disk after the next one.
KTEST_CASE(cache, store_during_copy)
{
	for (unsigned point = 0; point < 4; point++) {
		BlockSim disk({.units = kUnits, .seed = kt_.seed + 5 + point});
		{
			Fs fs(disk);
			REQUIRE(fs.format().done());
		}
		u64 ino = 0;
		{
			Cached c(disk);
			REQUIRE(c.mount().done());
			REQUIRE(c.create("mapped", ino).done());
			REQUIRE(c.write(ino, 0, pattern(8 * kBlock, 6)).done());
			REQUIRE(c.commit().done());
			FakePages::Memory* const memory = c.map(ino, 0);
			REQUIRE(memory != nullptr);
			memory->others = 1;
			CHECK(c.cache.unstable(ino));
			struct Hook {
				FakePages::Memory* memory;
				bool done;
			} hook{memory, false};
			const auto late = [](void* self) {
				auto* const h = static_cast<Hook*>(self);
				// Into the half of the page that the copy has taken already.
				h->done = h->done || FakePages::store(*h->memory, 3, 10, '!');
			};
			REQUIRE(FakePages::store(*memory, 3, 3000, '?')); // so that the page is copied
			if (point == 0) {
				late(&hook); // before the commit looks
			} else if (point == 1) {
				c.cache.mid_copy = late; // while its copy is made
				c.cache.mid_copy_self = &hook;
			}
			REQUIRE(c.commit().done());
			c.cache.mid_copy = nullptr;
			if (point == 2) {
				late(&hook); // after it
			}
			if (point == 3) { // through a page that has to come in first
				(void)c.cache.trim(1000, true);
				REQUIRE(!FakePages::store(*memory, 5, 10, '!'));
				REQUIRE(c.fault(ino, 5));
				REQUIRE(FakePages::store(*memory, 5, 10, '!'));
				hook.done = true;
			}
			REQUIRE(hook.done);
			REQUIRE(c.commit().done());
			// The program unmaps: after the next look the file is stable again.
			memory->others = 0;
			REQUIRE(c.commit().done());
			CHECK(!c.cache.unstable(ino) && !c.cache.mapped(ino));
		}
		Cached again(disk);
		REQUIRE(again.mount().done());
		const std::string page = again.read(ino, (point == 3 ? 5 : 3) * kBlock, kBlock);
		REQUIRE(page.size() == kBlock);
		CHECK_MSG(page[10] == '!', "a store during the copy is on the disk after the next commit");
		CHECK(point == 3 || page[3000] == '?');
	}
}

// §4.7: a file stays unstable while anybody else has its memory, whatever fids there are.
KTEST_CASE(cache, unmapped)
{
	BlockSim disk({.units = kUnits, .seed = kt_.seed + 9});
	{
		Fs fs(disk);
		REQUIRE(fs.format().done());
	}
	Cached c(disk);
	REQUIRE(c.mount().done());
	u64 ino = 0;
	REQUIRE(c.create("mapped", ino).done());
	REQUIRE(c.write(ino, 0, pattern(4 * kBlock, 7)).done());
	FakePages::Memory* const memory = c.map(ino, 0);
	REQUIRE(memory != nullptr);
	memory->others = 2; // a handle and a mapping
	REQUIRE(c.commit().done());
	CHECK_MSG(c.cache.unstable(ino), "a mapping is there, and the file counts as stable");
	memory->others = 1; // the handle is closed
	REQUIRE(c.commit().done());
	CHECK(c.cache.unstable(ino));
	REQUIRE(FakePages::store(*memory, 1, 0, '#'));
	memory->others = 0;
	std::vector<u64> stored, ended;
	c.cache.collect(stored, ended);
	CHECK(stored == std::vector<u64>{ino} && ended == std::vector<u64>{ino});
	CHECK(!c.cache.unstable(ino));
	REQUIRE(c.commit().done());
	CHECK(c.read(ino, kBlock, 1) == "#");
}

// §4.4: what a mapping left behind the end of a file is never in the file when it grows.
KTEST_CASE(cache, tail)
{
	for (unsigned way = 0; way < 3; way++) {
		BlockSim disk({.units = kUnits, .seed = kt_.seed + 10 + way});
		{
			Fs fs(disk);
			REQUIRE(fs.format().done());
		}
		auto c = std::make_unique<Cached>(disk);
		REQUIRE(c->mount().done());
		u64 ino = 0;
		REQUIRE(c->create("short", ino).done());
		REQUIRE(c->write(ino, 0, std::string(5000, 'x')).done());
		FakePages::Memory* const memory = c->map(ino, 0);
		REQUIRE(memory != nullptr);
		memory->others = 1;
		// Its last page has 904 bytes of the file, and the program stores behind them.
		REQUIRE(FakePages::store(*memory, 1, 2000, 'J'));
		REQUIRE(FakePages::store(*memory, 1, 4095, 'K'));
		if (way == 2) { // the junk is committed, and the page comes back from the disk
			REQUIRE(c->commit().done());
			c = std::make_unique<Cached>(disk);
			REQUIRE(c->mount().done());
		}
		if (way == 0) {
			REQUIRE(c->resize(ino, 3 * kBlock).done());
		} else {
			REQUIRE(c->write(ino, 2 * kBlock + 10, "end").done());
		}
		const std::string got = c->read(ino, 5000, 2 * kBlock - 5000);
		CHECK_MSG(got == std::string(2 * kBlock - 5000, '\0'),
		          "bytes from behind the old end are in the file");
		CHECK(c->read(ino, 4990, 10) == std::string(10, 'x'));
	}
}

// §4.3: a reader that goes on where it stopped gets pages ahead; any other gets none.
KTEST_CASE(cache, read_ahead)
{
	fss::ReadAhead sequential;
	u64 asked = 0, requests = 0, covered = 0, reads = 0;
	u64 ahead_to = 0;
	for (u64 at = 0; at < 8 * kMiB; at += u64{64} * 1024) {
		u64 first = 0, pages = 0;
		reads++;
		covered += at / kBlock + 16 <= ahead_to ? 1 : 0; // this read was asked for before
		sequential.read(at, u64{64} * 1024, first, pages);
		if (pages != 0) {
			CHECK(first == std::max(ahead_to, (at + u64{64} * 1024) / kBlock));
			requests++;
			asked += pages;
			ahead_to = first + pages;
		}
	}
	// 128 KiB, then twice as much up to 1 MiB: far fewer requests than reads.
	CHECK(reads == 128 && requests >= 8 && requests <= 16);
	CHECK(covered >= reads - 3);
	CHECK(asked * kBlock >= 7 * kMiB && asked * kBlock <= 10 * kMiB);

	fss::ReadAhead random;
	std::mt19937_64 rng(kt_.seed);
	u64 none = 0;
	for (unsigned i = 0; i < 1000; i++) {
		u64 first = 0, pages = 0;
		random.read((rng() % 4096) * 8192 + 1, 4096, first, pages);
		none += pages;
	}
	CHECK(none == 0);

	// Readers that take turns in one file each go on where they stopped.
	fss::ReadAhead several;
	u64 sent = 0;
	for (u64 at = 0; at < 2 * kMiB; at += u64{64} * 1024) {
		for (u64 reader = 0; reader < fss::ReadAhead::kReaders; reader++) {
			u64 first = 0, pages = 0;
			several.read(reader * 100 * kMiB + at, u64{64} * 1024, first, pages);
			CHECK(pages == 0 || first >= (reader * 100 * kMiB + at) / kBlock);
			sent += pages;
		}
	}
	CHECK_MSG(sent * kBlock >= fss::ReadAhead::kReaders * kMiB, "several readers spoil it");

	// What was asked for ahead is there when the reader comes to it.
	BlockSim disk({.units = kUnits, .seed = kt_.seed + 14});
	{
		Fs fs(disk);
		REQUIRE(fs.format().done());
	}
	u64 ino = 0;
	const std::string data = pattern(2 * kMiB, 8);
	{
		Cached c(disk);
		REQUIRE(c.mount().done());
		REQUIRE(c.create("long", ino).done());
		REQUIRE(c.write(ino, 0, data).done());
		REQUIRE(c.commit().done());
	}
	Cached c(disk);
	REQUIRE(c.mount().done());
	REQUIRE(c.run([&] { return c.engine.page_in(ino, 16, 32); }).done());
	std::string out(32 * kBlock, '\0');
	std::size_t got = 0;
	const Step s =
	    c.engine.read(ino, 16 * kBlock, {reinterpret_cast<u8*>(out.data()), out.size()}, got);
	CHECK(s.done() && got == out.size() && out == data.substr(16 * kBlock, 32 * kBlock));
}
