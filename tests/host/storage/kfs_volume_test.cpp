// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The KFS server's volume (system/servers/kfs) under the file protocol's library, on a disk in
// memory and with the tests' kernel for the page cache: what a client of LLD-06.2 sees of
// LLD-06.4's engine and LLD-06.8's mappings.
#include "../../../system/servers/kfs/volume.hpp"
#include "client.hpp"
#include "fake_pages.hpp"
#include "harness.hpp"

#include <kaos/ktest/ktest.hpp>

using namespace kaos::kfs;
using namespace kaos::test;
namespace fss = kaos::fsserver;

namespace {

constexpr u64 kUnits = 64 * kMiB / 512;
constexpr u64 kBlock = 4096;

struct World {
	BlockSim disk;
	FakePages kernel;
	TestClock clock;
	std::vector<std::string> lines;

	explicit World(u64 seed, bool format = true) : disk({.units = kUnits, .seed = seed})
	{
		if (format) {
			Fs fs(disk);
			(void)fs.format({.name = "Work"});
		}
	}
	Served::Host host()
	{
		return {.device = &disk,
		        .kernel = &kernel,
		        .clock = &clock,
		        .wait = [] { return true; },
		        .log = [this](const std::string& text) { lines.push_back(text); }};
	}
};
using KfsServer = ServerOf<Served>;
using KfsClient = ClientOf<KfsServer>;

std::string pattern(std::size_t n, u64 seed)
{
	std::string s(n, '\0');
	for (std::size_t i = 0; i < n; i++) {
		s[i] = char('a' + (i * 5 + seed * 3 + i / 4096) % 26);
	}
	return s;
}

int32_t write_all(KfsClient& c, uint32_t fid, const std::string& data)
{
	for (std::size_t at = 0; at < data.size(); at += 32768) {
		if (const int32_t s = c.write(fid, at, data.substr(at, 32768)); s != 0) {
			return s;
		}
	}
	return 0;
}
std::string read_all(KfsClient& c, uint32_t fid, std::size_t size)
{
	std::string all, piece;
	for (std::size_t at = 0; at < size; at += piece.size()) {
		if (c.read(fid, at, 32768, piece) != 0 || piece.empty()) {
			break;
		}
		all += piece;
	}
	return all;
}

} // namespace

KTEST_CASE(kfs_volume, files)
{
	World w(kt_.seed + 1);
	const std::string data = pattern(300'000, 1);
	{
		KfsServer s(w.host(), fss::CacheOptions{});
		Superblock sb{};
		REQUIRE(s.volume.probe(sb));
		CHECK(std::string(sb.name) == "Work");
		REQUIRE(s.volume.mount(false));
		KfsClient c(s);
		kaos_fs_info info{};
		const Answer ia = c.ask(KAOS_FS_INFO, {});
		REQUIRE(ia.tag == KAOS_FS_DONE && ia.bytes.size() == sizeof info);
		std::memcpy(&info, ia.bytes.data(), sizeof info);
		CHECK(std::string(info.fs_name) == "kfs" && std::string(info.volume_name) == "Work");
		CHECK((info.flags & KAOS_FS_IS_PERSISTENT) != 0 && (info.flags & KAOS_FS_IS_READONLY) == 0);
		CHECK(info.blocks == 64 * kMiB / kBlock && info.free_blocks < info.blocks);

		REQUIRE(c.walk(0, "docs", 1, kAll, KAOS_FS_WALK_CREATE | KAOS_FS_WALK_MAKE_DIR).status ==
		        0);
		REQUIRE(c.walk(1, "big.bin", 2, kAll, KAOS_FS_WALK_CREATE).status == 0);
		REQUIRE(c.walk(1, "small.txt", 3, kAll, KAOS_FS_WALK_CREATE).status == 0);
		REQUIRE(write_all(c, 2, data) == 0);
		REQUIRE(c.write(3, 0, "hello") == 0);
		CHECK(read_all(c, 2, data.size()) == data);
		kaos_node_info n{};
		REQUIRE(c.stat(2, n) == 0);
		CHECK(n.size == data.size() && (n.mode & KAOS_MODE_TYPE) == KAOS_MODE_FILE &&
		      n.links == 1 && (n.flags & KAOS_NODE_UNSTABLE) == 0);
		std::vector<std::string> names;
		REQUIRE(c.list(1, names) == 0);
		CHECK((names == std::vector<std::string>{"big.bin", "small.txt"}));
		// `..` from a directory, and a link that is followed.
		const Walk up = c.walk(1, "..", 4);
		CHECK(up.status == 0 && up.info.ino == kRootIno);
		REQUIRE(c.symlink(0, "short", "docs/small.txt") == 0);
		const Walk through = c.walk(0, "short", 5);
		CHECK(through.status == 0 && through.result == KAOS_FS_WALKED_DONE &&
		      through.info.size == 5);
		REQUIRE(c.rename(1, "small.txt", 0, "moved.txt") == 0);
		CHECK(c.walk(1, "small.txt", 6).status == fss::kEntryNotFound);
		std::string text;
		REQUIRE(c.walk(0, "moved.txt", 6).status == 0);
		CHECK(c.read(6, 0, 100, text) == 0 && text == "hello");
		REQUIRE(c.resize(2, 100'000) == 0);
		CHECK(read_all(c, 2, 200'000) == data.substr(0, 100'000));
		// Attributes.
		CHECK(status_of(c.ask(KAOS_FS_ATTR_WRITE, {KfsClient::two(6, 'CSTR'), 0, 4},
		                      "kindA greeting")) == 0);
		const Answer got = c.ask(KAOS_FS_ATTR_READ, {6, 2, 100}, "kind");
		CHECK(got.tag == KAOS_FS_DONE);
		REQUIRE(c.stat(6, n) == 0);
		CHECK((n.flags & KAOS_NODE_HAS_ATTRIBUTES) != 0);
		CHECK(status_of(c.ask(KAOS_FS_ATTR_REMOVE, {6}, "kind")) == 0);
		CHECK(status_of(c.ask(KAOS_FS_ATTR_REMOVE, {6}, "kind")) == fss::kEntryNotFound);
		REQUIRE(c.remove(1, "big.bin") == 0);
		REQUIRE(c.walk(1, "kept.bin", 7, kAll, KAOS_FS_WALK_CREATE).status == 0);
		REQUIRE(write_all(c, 7, data) == 0);
		const u64 before = s.volume.durable_txn();
		REQUIRE(c.sync(7) == 0);
		CHECK(s.volume.durable_txn() > before);
		// Written after the sync, and never committed: the next server does not have it.
		REQUIRE(c.write(6, 0, "HELLO") == 0);
	}
	{
		Superblock sb{};
		KfsServer s(w.host(), fss::CacheOptions{});
		REQUIRE(s.volume.probe(sb));
		CHECK((sb.flags & kSuperClean) == 0); // it was not told to stop
		REQUIRE(s.volume.mount(false));
		KfsClient c(s);
		REQUIRE(c.walk(0, "docs/kept.bin", 1).status == 0);
		CHECK(read_all(c, 1, data.size()) == data);
		std::string text;
		REQUIRE(c.walk(0, "moved.txt", 2).status == 0);
		CHECK(c.read(2, 0, 100, text) == 0 && text == "hello");
		CHECK(c.walk(0, "docs/big.bin", 3).status == fss::kEntryNotFound);
		REQUIRE(c.write(2, 0, "HELLO") == 0);
		// STOP: all of it committed, and the superblock says CLEAN.
		while (s.volume.tend()) {
		}
		REQUIRE(s.volume.unmount());
		REQUIRE(s.volume.probe(sb));
		CHECK((sb.flags & kSuperClean) != 0);
	}
	KfsServer s(w.host(), fss::CacheOptions{});
	REQUIRE(s.volume.mount(true));
	KfsClient c(s);
	std::string text;
	REQUIRE(c.walk(0, "moved.txt", 2).status == 0);
	CHECK(c.read(2, 0, 100, text) == 0 && text == "HELLO");
	CHECK(c.write(2, 0, "no") == fss::kReadOnlyDevice);
	CHECK(status_of(c.ask(KAOS_FS_MAP, {KfsClient::two(2, KAOS_FS_READ | KAOS_FS_WRITE), 0})) ==
	      fss::kReadOnlyDevice);
	CHECK(w.lines.empty());
}

KTEST_CASE(kfs_volume, not_kfs)
{
	World w(kt_.seed + 2, false);
	Served v(w.host(), fss::CacheOptions{});
	Superblock sb{};
	CHECK(!v.probe(sb));
	CHECK(!v.mount(false));
}

// MAP, the pager's side of a fault, and a commit that finds what a mapping stored (§4.5, §4.7).
KTEST_CASE(kfs_volume, map)
{
	World w(kt_.seed + 3);
	const std::string data = pattern(3 * kMiB, 2);
	KfsServer s(w.host(), fss::CacheOptions{});
	REQUIRE(s.volume.mount(false));
	KfsClient c(s);
	REQUIRE(c.walk(0, "mapped", 1, kAll, KAOS_FS_WALK_CREATE).status == 0);
	REQUIRE(c.walk(0, "tiny", 2, kAll, KAOS_FS_WALK_CREATE).status == 0);
	REQUIRE(c.walk(0, "dir", 3, kAll, KAOS_FS_WALK_CREATE | KAOS_FS_WALK_MAKE_DIR).status == 0);
	REQUIRE(write_all(c, 1, data) == 0);
	REQUIRE(c.write(2, 0, "tiny") == 0); // it is in the tree
	REQUIRE(c.sync(1) == 0);
	(void)s.volume.cache().trim(100000, true);
	CHECK(s.volume.cache().pages() == 0);

	constexpr uint32_t kRead = KAOS_FS_READ, kBoth = KAOS_FS_READ | KAOS_FS_WRITE;
	CHECK(status_of(c.ask(KAOS_FS_MAP, {KfsClient::two(3, kRead), 0})) == fss::kIsADirectory);
	CHECK(status_of(c.ask(KAOS_FS_MAP, {KfsClient::two(1, KAOS_FS_WRITE), 0})) == kBadRequest);
	REQUIRE(c.dup(1, 9, KAOS_FS_READ) == 0);
	CHECK(status_of(c.ask(KAOS_FS_MAP, {KfsClient::two(9, kBoth), 0})) == kRefused);

	// The second segment has the offset: its first byte is at 2 MiB.
	const Answer second = c.ask(KAOS_FS_MAP, {KfsClient::two(1, kBoth), 2 * kMiB + 5});
	REQUIRE(second.tag == KAOS_FS_DONE && second.give != 0 && second.count == 2);
	CHECK(second.words[0] == 2 * kMiB && second.words[1] == kMiB);
	FakePages::Memory& high = w.kernel.at(second.give);
	uint8_t byte = 0;
	CHECK(!FakePages::load(high, 7, 1, byte)); // a fault
	REQUIRE(s.volume.fault(high.value, 7));
	REQUIRE(FakePages::load(high, 7, 1, byte));
	CHECK(byte == uint8_t(data[2 * kMiB + 7 * kBlock + 1]));
	CHECK(FakePages::load(high, 15, 0, byte) && !FakePages::load(high, 16, 0, byte)); // 16 around
	CHECK(!s.volume.fault(high.value, 256));   // behind the file's end
	CHECK(!s.volume.fault(high.value + 4, 0)); // no such file
	CHECK(s.volume.fault(high.value, 7));      // two threads faulted

	kaos_node_info n{};
	REQUIRE(c.stat(1, n) == 0);
	CHECK((n.flags & KAOS_NODE_UNSTABLE) != 0);
	const u64 version = n.data_version;
	REQUIRE(FakePages::store(high, 7, 1, '#'));
	std::string text;
	CHECK(c.read(1, 2 * kMiB + 7 * kBlock, 3, text) == 0 && text[1] == '#'); // one cache
	REQUIRE(c.write(1, 2 * kMiB + 7 * kBlock + 2, "$") == 0);
	CHECK(FakePages::load(high, 7, 2, byte) && byte == '$');
	// The time of the commit has come: it finds the store.
	w.clock.time += kCommitEvery;
	(void)s.volume.tend();
	REQUIRE(c.stat(1, n) == 0);
	CHECK(n.data_version > version && (n.flags & KAOS_NODE_UNSTABLE) != 0);
	// The program is gone, with its handle and its mapping.
	high.others = 0;
	(void)s.volume.tend(true);
	REQUIRE(c.stat(1, n) == 0);
	CHECK((n.flags & KAOS_NODE_UNSTABLE) == 0);

	// A file in the tree gets pages when it is mapped for writing.
	const Answer tiny = c.ask(KAOS_FS_MAP, {KfsClient::two(2, kBoth), 0});
	REQUIRE(tiny.tag == KAOS_FS_DONE && tiny.give != 0);
	FakePages::Memory& low = w.kernel.at(tiny.give);
	CHECK(tiny.words[0] == 0 && tiny.words[1] == kBlock);
	CHECK(FakePages::load(low, 0, 0, byte) && byte == 't');
	REQUIRE(FakePages::store(low, 0, 0, 'T'));
	REQUIRE(c.write(2, 4, "!") == 0); // it does not go back into the tree under the mapping
	CHECK(FakePages::load(low, 0, 4, byte) && byte == '!');
	low.others = 0;
	REQUIRE(c.sync(2) == 0);

	KfsServer again(w.host(), fss::CacheOptions{});
	REQUIRE(again.volume.mount(false));
	KfsClient d(again);
	REQUIRE(d.walk(0, "mapped", 1).status == 0 && d.walk(0, "tiny", 2).status == 0);
	const char want[] = {data[2 * kMiB + 7 * kBlock], '#', '$', 0};
	CHECK(d.read(1, 2 * kMiB + 7 * kBlock, 3, text) == 0 && text == want);
	CHECK(d.read(2, 0, 10, text) == 0 && text == "Tiny!");
}
