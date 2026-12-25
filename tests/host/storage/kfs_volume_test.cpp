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
#include "model.hpp"

#include <algorithm>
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
		// PREALLOCATE, and an attribute that is written in parts and is longer than a tree keeps.
		REQUIRE(c.preallocate(6, 3, 1'000'000) == 0);
		REQUIRE(c.stat(6, n) == 0);
		CHECK(n.size == 1'000'003 && n.allocated >= 1'000'003);
		CHECK(c.preallocate(6, 0, 0) == fss::kBadValue);
		CHECK(c.preallocate(6, 0, u64{1} << 40) == fss::kDeviceFull);
		CHECK(c.preallocate(0, 0, 4096) != 0);
		CHECK(c.read(6, 0, 10, text) == 0 && text == std::string("hello\0\0\0\0\0", 10));
		REQUIRE(c.resize(6, 5) == 0);
		const std::string long_one = pattern(200'000, 9);
		for (std::size_t at = 0; at < long_one.size(); at += 20'000) {
			REQUIRE(status_of(c.ask(KAOS_FS_ATTR_WRITE, {KfsClient::two(6, 'CSTR'), at, 5},
			                        "cover" + long_one.substr(at, 20'000))) == 0);
		}
		const Answer cover = c.ask(KAOS_FS_ATTR_READ, {6, 123'456, 100}, "cover");
		CHECK(cover.tag == KAOS_FS_DONE && cover.words[1] == long_one.size() &&
		      std::string(cover.bytes.begin(), cover.bytes.end()) == long_one.substr(123'456, 100));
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
	using Fault = Served::Fault;
	REQUIRE(s.volume.fault(high.value, 7) == Fault::Done);
	REQUIRE(FakePages::load(high, 7, 1, byte));
	CHECK(byte == uint8_t(data[2 * kMiB + 7 * kBlock + 1]));
	CHECK(FakePages::load(high, 15, 0, byte) && !FakePages::load(high, 16, 0, byte)); // 16 around
	CHECK(s.volume.fault(high.value, 256) == Fault::Refused);   // behind the file's end
	CHECK(s.volume.fault(high.value + 4, 0) == Fault::Refused); // no such file
	CHECK(s.volume.fault(high.value, 7) == Fault::Done);        // two threads faulted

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

// The scrub in the server (LLD-06.4 §4.11): asked for by TEND, and by itself every 30 days; one
// part in eight of the time, and never while a client asks.
KTEST_CASE(kfs_volume, scrub)
{
	World w(kt_.seed + 4);
	std::string data = pattern(3 * kMiB, 3);
	for (u64 b = 0; b < data.size() / kBlock; b++) {
		std::memcpy(data.data() + b * kBlock, &b, sizeof b); // no two blocks are alike
	}
	const auto state_of = [](KfsClient& c, uint64_t op, uint32_t fid, uint64_t from,
	                         std::vector<kaos_fs_bad>* bad = nullptr) {
		const Answer a = c.ask(KAOS_FS_TEND, {op, fid, from});
		kaos_fs_tend t{};
		if (a.tag != KAOS_FS_DONE || a.bytes.size() < sizeof t) {
			t.running = 99;
			return t;
		}
		std::memcpy(&t, a.bytes.data(), sizeof t);
		for (size_t at = sizeof t; bad != nullptr && at < a.bytes.size();
		     at += sizeof(kaos_fs_bad)) {
			std::memcpy(&bad->emplace_back(), a.bytes.data() + at, sizeof(kaos_fs_bad));
		}
		return t;
	};
	u64 ino = 0;
	{
		KfsServer s(w.host(), fss::CacheOptions{});
		REQUIRE(s.volume.mount(false));
		KfsClient c(s);
		REQUIRE(c.walk(0, "big", 1, kAll, KAOS_FS_WALK_CREATE).status == 0);
		REQUIRE(write_all(c, 1, data) == 0);
		kaos_node_info n{};
		REQUIRE(c.stat(1, n) == 0);
		ino = n.ino;
		REQUIRE(s.volume.unmount());
	}
	// Twelve of its blocks go bad: more than one reply has room for.
	std::vector<u8> image = w.disk.image();
	std::set<u64> spoiled;
	for (u64 b = 0; b < 12; b++) {
		const u64 at = b * 61 * kBlock;
		const auto it = std::search(image.begin(), image.end(), data.begin() + ptrdiff_t(at),
		                            data.begin() + ptrdiff_t(at + kBlock),
		                            [](u8 x, char y) { return x == u8(y); });
		REQUIRE(it != image.end());
		it[9] ^= 4;
		spoiled.insert(at);
	}
	BlockSim bad({.units = kUnits, .seed = 9}, image);
	Served::Host host = w.host();
	host.device = &bad;
	KfsServer s(host, fss::CacheOptions{});
	REQUIRE(s.volume.mount(false));
	KfsClient c(s);
	REQUIRE(c.walk(0, "big", 1).status == 0);

	// It is the volume's: MANAGE is needed. The defragmenter's ops are not there.
	REQUIRE(c.dup(1, 2, KAOS_FS_READ) == 0);
	CHECK(status_of(c.ask(KAOS_FS_TEND, {KAOS_FS_TEND_SCRUB, 2, 0})) == kRefused);
	CHECK(c.ask(KAOS_FS_TEND, {5, 1, 0}).tag == KAOS_FS_UNSUPPORTED);
	const kaos_fs_tend before = state_of(c, KAOS_FS_TEND_STATE, 1, 0);
	CHECK(before.running == 0 && before.nodes == 0);

	// A new volume counts from its first use: nothing before the 30 days are over.
	(void)s.volume.tend();
	w.clock.time += kScrubEvery - 10'000'000'000;
	(void)s.volume.tend();
	CHECK(!s.volume.engine().scrub_stat().running);
	w.clock.time += 20'000'000'000;
	(void)s.volume.tend(false, false); // a client has asked: not now
	CHECK(!s.volume.engine().scrub_stat().running);
	(void)s.volume.tend();
	CHECK(s.volume.engine().scrub_stat().running);
	// Stopped, it does not count as done: it begins again.
	CHECK(state_of(c, KAOS_FS_TEND_SCRUB_STOP, 1, 0).running == 0);
	w.clock.time += kScrubPause * kScrubShare;
	(void)s.volume.tend();
	CHECK(s.volume.engine().scrub_stat().running);
	CHECK(state_of(c, KAOS_FS_TEND_SCRUB_STOP, 1, 0).running == 0);

	// On battery nothing begins by itself, and what is under way waits. What is asked for goes on.
	CHECK(state_of(c, KAOS_FS_TEND_AUTO_OFF, 1, 0).running == 0);
	w.clock.time += kScrubPause * kScrubShare;
	(void)s.volume.tend();
	CHECK(!s.volume.engine().scrub_stat().running);
	CHECK(state_of(c, KAOS_FS_TEND_AUTO_ON, 1, 0).running == 0);
	(void)s.volume.tend();
	CHECK(state_of(c, KAOS_FS_TEND_AUTO_OFF, 1, 0).running == 1);
	const u64 nodes = s.volume.engine().scrub_stat().nodes;
	w.clock.time += kScrubPause * kScrubShare;
	(void)s.volume.tend();
	CHECK(s.volume.engine().scrub_stat().nodes == nodes);
	CHECK(state_of(c, KAOS_FS_TEND_SCRUB_STOP, 1, 0).running == 0);

	// Asked for. Between two steps is a pause; a tend() before its end does nothing.
	CHECK(state_of(c, KAOS_FS_TEND_SCRUB, 1, 0).running == 1);
	(void)s.volume.tend();
	const Engine::ScrubStat one = s.volume.engine().scrub_stat();
	(void)s.volume.tend();
	const Engine::ScrubStat same = s.volume.engine().scrub_stat();
	CHECK(one.nodes == same.nodes && one.blocks == same.blocks);
	CHECK(s.volume.next_tend() > w.clock.time);
	for (unsigned i = 0; s.volume.engine().scrub_stat().running; i++) {
		REQUIRE(i < 100000);
		w.clock.time = s.volume.next_tend();
		(void)s.volume.tend();
	}
	std::vector<kaos_fs_bad> found;
	const kaos_fs_tend after = state_of(c, KAOS_FS_TEND_STATE, 1, 0, &found);
	CHECK(after.running == 0 && after.bad == 12 && after.lost == 0 && after.healed == 0);
	CHECK(after.blocks >= 3 * kMiB / kBlock && after.nodes > 0);
	CHECK(after.last >= u64(w.clock.time / 1'000'000'000) - 1);
	REQUIRE(found.size() == KAOS_FS_BAD_MAX);
	(void)state_of(c, KAOS_FS_TEND_STATE, 1, found.size(), &found);
	REQUIRE(found.size() == 12);
	std::set<u64> places;
	for (const kaos_fs_bad& b : found) {
		CHECK(b.ino == ino);
		places.insert(b.offset);
	}
	CHECK(places == spoiled);

	// When it ended is on the disk: after a restart the next 30 days are not over at once.
	REQUIRE(s.volume.unmount());
	KfsServer again(host, fss::CacheOptions{});
	REQUIRE(again.volume.mount(false));
	w.clock.time += kScrubEvery / 2;
	(void)again.volume.tend();
	CHECK(!again.volume.engine().scrub_stat().running);
	w.clock.time += kScrubEvery / 2 + 2'000'000'000;
	(void)again.volume.tend();
	CHECK(again.volume.engine().scrub_stat().running);
}

// ---- Nothing waits (LLD-06.4 §7) ----

namespace {

bool whole(const std::vector<u8>& image)
{
	const CheckReport r = check_disk(
	    [&](u64 unit, u32 units, u8* to) {
		    std::memcpy(to, image.data() + unit * 512, std::size_t{units} * 512);
	    },
	    image.size());
	for (const std::string& p : r.problems) {
		std::fprintf(stderr, "kfs_check: %s\n", p.c_str());
	}
	return r.ok();
}

// The disk answers when the test says so.
class Gate final : public BlockDevice
{
  public:
	explicit Gate(BlockDevice& device) : device_(device) {}
	BlockInfo info() const override { return device_.info(); }
	bool submit(const BlockRequest& r) override
	{
		(r.op == BlockRequest::Read ? reads : others)++;
		waited += r.sync ? 1 : 0;
		later += r.sync ? 0 : 1;
		return device_.submit(r);
	}
	bool next(BlockCompletion& out) override
	{
		if (open == 0 || !device_.next(out)) {
			return false;
		}
		open--;
		return true;
	}
	u64 open = ~u64{0}; // so many answers may come
	u64 reads = 0, others = 0;
	u64 waited = 0, later = 0; // the classes of LLD-05.5 §4.4

  private:
	BlockDevice& device_;
};

// One caller of the volume: what it asks now, until that is answered.
struct Asked {
	u64 call = 0;
	std::function<fss::Step()> step;
	bool open = false;
	fss::Step answer{};
};

struct Turns {
	World& w;
	Gate gate;
	Served volume;
	u64 calls = 0;

	Turns(World& world, const fss::CacheOptions& cache)
	    : w(world), gate(w.disk), volume(host(), cache)
	{
	}
	Served::Host host()
	{
		Served::Host h = w.host();
		h.device = &gate;
		return h;
	}
	// False: it missed.
	bool ask(Asked& a)
	{
		if (!a.open) {
			a.open = true;
			a.call = ++calls;
		}
		(void)volume.begin(a.call);
		a.answer = a.step();
		volume.end(a.call, !a.answer.miss());
		a.open = a.answer.miss();
		return !a.open;
	}
};

} // namespace

// Ten callers at once, each in a directory of its own, whose answers from the disk come in any
// order and at any time, with a small cache: each of them sees what it would see alone, and so
// does who mounts the volume afterwards.
KTEST_CASE(kfs_volume, turns)
{
	World w(kt_.seed + 11);
	std::mt19937_64 rng(kt_.seed * 77 + 5);
	struct Caller {
		Asked asked;
		u64 dir = 0;
		std::map<std::string, std::pair<u64, std::string>> files; // name: number, contents
		std::string name, buffer;
		u64 made = 0;
		u32 count = 0;
		std::function<bool()> then; // after the answer; false: it is wrong
		std::string what;
		bool busy = false; // it has chosen, and has no answer yet
	};
	std::vector<Caller> callers(10);
	u64 answers = 0, waited = 0;
	{
		Turns t(w, {.budget = 200});
		REQUIRE(t.volume.mount(false));
		for (std::size_t i = 0; i < callers.size(); i++) {
			fss::Ino dir = 0;
			REQUIRE(t.volume.create(1, "dir" + std::to_string(i), kModeDir | 0755, {}, dir).done());
			callers[i].dir = dir;
		}
		const auto choose = [&](Caller& c) {
			fss::Volume& v = t.volume;
			c.then = [] { return true; };
			const u64 what = rng() % 100;
			if (c.files.empty() || (what < 12 && c.files.size() < 12)) {
				c.name = "file" + std::to_string(rng() % 1000);
				c.what = "create";
				const bool there = c.files.contains(c.name);
				c.asked.step = [&] {
					return v.create(c.dir, c.name, kModeFile | 0644, {}, c.made);
				};
				c.then = [&c, there] {
					if (there) {
						return c.asked.answer.status == fss::kFileExists;
					}
					c.files[c.name] = {c.made, ""};
					return c.asked.answer.done();
				};
				return;
			}
			auto it = c.files.begin();
			std::advance(it, ptrdiff_t(rng() % c.files.size()));
			c.name = it->first;
			const u64 ino = it->second.first;
			std::string& data = it->second.second;
			if (what < 45) {
				const u64 at = rng() % (data.size() + 5000);
				const u64 size = rng() % 4 == 0 ? 1 + rng() % 90'000 : 1 + rng() % 9000;
				c.buffer = pattern(size, rng());
				c.what = "write";
				c.asked.step = [&v, &c, ino, at] {
					return v.write(ino, at,
					               {reinterpret_cast<const u8*>(c.buffer.data()), c.buffer.size()},
					               c.count);
				};
				c.then = [&c, &data, at] {
					data.resize(std::max<u64>(data.size(), at + c.buffer.size()), '\0');
					data.replace(at, c.buffer.size(), c.buffer);
					return c.asked.answer.done() && c.count == c.buffer.size();
				};
			} else if (what < 78) {
				const u64 at = data.empty() ? 0 : rng() % data.size();
				c.buffer.assign(1 + rng() % 60'000, '\0');
				c.what = "read";
				c.asked.step = [&v, &c, ino, at] {
					return v.read(ino, at,
					              {reinterpret_cast<u8*>(c.buffer.data()), c.buffer.size()},
					              c.count);
				};
				c.then = [&c, &data, at] {
					return c.asked.answer.done() &&
					       data.substr(at, c.buffer.size()) == c.buffer.substr(0, c.count) &&
					       c.count == std::min<u64>(c.buffer.size(), data.size() - at);
				};
			} else if (what < 84) {
				const u64 size = rng() % (data.size() + 2000);
				c.what = "size";
				c.asked.step = [&v, ino, size] {
					return v.set_stat(ino, {.mask = KAOS_FS_SET_SIZE, .size = size});
				};
				c.then = [&c, &data, size] {
					data.resize(size, '\0');
					return c.asked.answer.done();
				};
			} else if (what < 90) {
				c.what = "remove";
				c.asked.step = [&v, &c] { return v.remove(c.dir, c.name); };
				c.then = [&c] {
					c.files.erase(c.name);
					return c.asked.answer.done();
				};
			} else if (what < 95) {
				c.what = "sync";
				c.asked.step = [&v, ino] { return v.sync(ino, false); };
				c.then = [&c] { return c.asked.answer.done(); };
			} else {
				c.what = "rename";
				c.buffer = "new" + std::to_string(rng() % 1000);
				c.asked.step = [&v, &c] { return v.rename(c.dir, c.name, c.dir, c.buffer); };
				c.then = [&c] {
					const auto moved = c.files[c.name];
					c.files.erase(c.name);
					c.files[c.buffer] = moved;
					return c.asked.answer.done();
				};
			}
		};
		t.gate.open = 0;
		u64 quiet = 0;
		static std::string wrong;
		for (u64 round = 0; answers < 6000 || quiet == 0; round++) {
			REQUIRE(round < 4'000'000);
			quiet = 0;
			for (Caller& c : callers) {
				if (!c.busy && answers >= 6000) {
					continue;
				}
				if (!c.busy) {
					choose(c);
					c.busy = true;
				}
				quiet++;
				if (rng() % 3 == 0) {
					continue; // it is not its turn
				}
				if (!t.ask(c.asked)) {
					waited++;
					continue;
				}
				answers++;
				c.busy = false;
				wrong = c.what + " of " + c.name + ": " + std::to_string(c.asked.answer.status);
				CHECK_MSG(c.then(), wrong.c_str());
			}
			quiet = quiet == 0 ? 1 : 0;
			t.gate.open = rng() % 4;
			(void)t.volume.arrived();
			(void)t.volume.turn(false);
			t.gate.open = 0;
			w.clock.time += 3'000'000;
			if (rng() % 64 == 0) {
				t.volume.engine().trim(0);
			}
			REQUIRE(!t.volume.failed());
		}
		t.gate.open = ~u64{0};
		REQUIRE(t.volume.unmount());
	}
	CHECK(waited > 1000);
	for (const std::string& line : w.lines) {
		static std::string said;
		said = line;
		CHECK_MSG(false, said.c_str()); // not a checksum was wrong
	}
	KfsServer again(w.host(), fss::CacheOptions{});
	REQUIRE(again.volume.mount(false));
	for (const Caller& c : callers) {
		std::size_t there = 0;
		for (u64 cookie = 0;; there++) {
			fss::DirEntry e;
			REQUIRE(again.volume.read_dir(c.dir, cookie, e).done());
			if (e.ino == 0) {
				break;
			}
			cookie = e.next;
			const auto it = c.files.find(e.name);
			REQUIRE(it != c.files.end());
			const std::string& want = it->second.second;
			std::string got(want.size() + 1, '\0');
			u32 count = 0;
			REQUIRE(
			    again.volume.read(e.ino, 0, {reinterpret_cast<u8*>(got.data()), got.size()}, count)
			        .done());
			got.resize(count);
			CHECK(got == want);
		}
		CHECK(there == c.files.size());
	}
	REQUIRE(again.volume.unmount());
	CHECK(whole(w.disk.image()));
}

// `kfs.numbers`: a write is in the transaction that was open then, or in an earlier one. The next
// server tells a client by that number whether its write is lost (LLD-06.2 §4.12). Pages are
// written while commits go through the cache, and whatever disk a crash leaves at any moment has
// what it must.
KTEST_CASE(kfs_volume, numbers)
{
	World w(kt_.seed + 13);
	std::mt19937_64 rng(kt_.seed * 31 + 7);
	Turns t(w, fss::CacheOptions{});
	REQUIRE(t.volume.mount(false));
	fss::Ino big = 0, marks = 0;
	REQUIRE(t.volume.create(1, "big", kModeFile | 0644, {}, big).done());
	REQUIRE(t.volume.create(1, "marks", kModeFile | 0644, {}, marks).done());
	const auto bytes = [](const std::string& s) {
		return std::span(reinterpret_cast<const u8*>(s.data()), s.size());
	};
	constexpr u64 kPages = 2000;
	u32 count = 0;
	REQUIRE(t.volume.write(marks, 0, bytes(std::string(kPages * kBlock, 0)), count).done());
	REQUIRE(t.volume.sync(marks, false).done());
	std::vector<u64> places(kPages), numbers;
	std::iota(places.begin(), places.end(), u64{0});
	std::shuffle(places.begin(), places.end(), rng);
	u64 crashes = 0, between = 0;
	while (numbers.size() + 200 < kPages) {
		REQUIRE(t.volume.write(big, 0, bytes(pattern(4 * kMiB, rng())), count).done());
		Asked sync{.step = [&] { return t.volume.sync(big, false); }};
		t.gate.open = 0;
		while (!t.ask(sync)) {
			(void)t.volume.arrived();
			(void)t.volume.turn(false);
			t.gate.open = rng() % 8;
			Asked mark{.step = [&] {
				return t.volume.write(marks, places[numbers.size()] * kBlock, bytes("x"), count);
			}};
			if (numbers.size() < kPages && t.ask(mark)) {
				REQUIRE(mark.answer.done());
				numbers.push_back(t.volume.open_txn());
			}
			if (rng() % 16 != 0) {
				continue;
			}
			crashes++;
			World after(0, false);
			after.disk.image() = w.disk.image();
			Served volume(after.host(), fss::CacheOptions{});
			REQUIRE(volume.mount(false));
			for (std::size_t i = 0; i < numbers.size(); i++) {
				u8 there = 0;
				REQUIRE(volume.read(marks, places[i] * kBlock, {&there, 1}, count).done());
				if (numbers[i] <= volume.mounted_txn()) {
					CHECK_MSG(there == 'x', "a write is lost, and its number says that it is not");
				} else {
					between += there == 0 ? 1 : 0;
				}
			}
		}
		REQUIRE(sync.answer.done());
	}
	CHECK(crashes > 20 && between > 20);
	t.gate.open = ~u64{0};
	REQUIRE(t.volume.unmount());
}

// `kfs.stall`: a commit of 24 MiB is under way, and the disk answers nothing at all. Whoever
// needs nothing from the disk is served, after no more than kCloseBlocks were copied; a program
// that writes on and on waits, so that the commit closes; and SYNC is not answered early.
KTEST_CASE(kfs_volume, stall)
{
	World w(kt_.seed + 12);
	Turns t(w, fss::CacheOptions{});
	REQUIRE(t.volume.mount(false));
	fss::Ino big = 0, small = 0;
	REQUIRE(t.volume.create(1, "big", kModeFile | 0644, {}, big).done());
	REQUIRE(t.volume.create(1, "small", kModeFile | 0644, {}, small).done());
	const std::string data = pattern(24 * kMiB, 2), piece = pattern(20'000, 4);
	const auto bytes = [](const std::string& s) {
		return std::span(reinterpret_cast<const u8*>(s.data()), s.size());
	};
	u32 count = 0;
	REQUIRE(t.volume.write(big, 0, bytes(data), count).done());
	REQUIRE(t.volume.write(small, 0, bytes(piece), count).done());

	t.gate.open = 0;
	Asked sync{.step = [&] { return t.volume.sync(big, false); }};
	CHECK(!t.ask(sync));
	u64 copied = 0, most = 0, turns = 0, writes = 0, held_up = 0;
	// Faster than the commit copies: 1.5 MiB a turn.
	const std::string fast = pattern(3 * kMiB / 2, 4);
	Asked writer{.step = [&] { return t.volume.write(small, 0, bytes(fast), count); }};
	bool more = true;
	while (more) {
		REQUIRE(++turns < 1000);
		(void)t.volume.arrived();
		const u64 before = t.volume.cache().counters().copies;
		more = t.volume.turn(false);
		const u64 step = t.volume.cache().counters().copies - before;
		most = std::max(most, step);
		copied += step;
		// Between two turns, with not one answer from the disk:
		Asked reader{.step = [&] {
			std::string got(100, '\0');
			const fss::Step s =
			    t.volume.read(small, 0, {reinterpret_cast<u8*>(got.data()), got.size()}, count);
			return s.done() && got != piece.substr(0, 100) ? fss::Step::fail(-1) : s;
		}};
		kaos_node_info n{};
		Asked stat{.step = [&] { return t.volume.stat(big, n); }};
		CHECK(t.ask(reader) && reader.answer.done());
		CHECK(t.ask(stat) && n.size == data.size());
		if (t.ask(writer)) {
			writes++;
		} else {
			held_up++;
		}
		CHECK(!t.ask(sync));
	}
	CHECK_MSG(most <= 256, "a commit copies more than 1 MiB while others wait");
	CHECK(copied >= 24 * kMiB / kBlock);
	CHECK(turns >= 24 && writes > 0 && held_up > 0);
	// The disk answers, one thing at a time; SYNC when all of it is durable.
	while (!t.ask(sync)) {
		REQUIRE(++turns < 100'000);
		t.gate.open = 1;
		(void)t.volume.arrived();
		(void)t.volume.turn(false);
	}
	CHECK(sync.answer.done() && t.volume.durable_txn() + 1 >= t.volume.open_txn());
	t.gate.open = ~u64{0};
	REQUIRE(t.volume.unmount());
	CHECK(whole(w.disk.image()));
}

// HLD-06 §4.2: what somebody waits for goes to the disk in the class SYNC, and the rest behind it:
// a scan, reading ahead, the scrub, and a commit that no SYNC waits for.
KTEST_CASE(kfs_volume, classes)
{
	World w(kt_.seed + 13);
	const std::string data = pattern(4 * kMiB, 2);
	fss::Ino big = 0, node = 0;
	u32 count = 0;
	{
		Turns t(w, fss::CacheOptions{});
		REQUIRE(t.volume.mount(false));
		REQUIRE(t.volume.create(1, "big", kModeFile | 0644, {}, big).done());
		REQUIRE(
		    t.volume.write(big, 0, {reinterpret_cast<const u8*>(data.data()), data.size()}, count)
		        .done());
		for (unsigned i = 0; i < 2000; i++) {
			REQUIRE(t.volume.create(1, "f" + std::to_string(i), kModeFile | 0644, {}, node).done());
		}
		REQUIRE(t.volume.unmount());
	}
	Turns t(w, fss::CacheOptions{});
	REQUIRE(t.volume.mount(false));
	u64 waited = 0, later = 0;
	const auto since = [&] { // what went out in both classes since it was asked last
		const std::pair<u64, u64> out{t.gate.waited - waited, t.gate.later - later};
		waited = t.gate.waited;
		later = t.gate.later;
		return out;
	};
	(void)since();
	t.volume.behind(true);
	fss::Ino at = 0;
	u64 nodes = 0;
	do {
		REQUIRE(t.volume.node_next(at, at).done());
		nodes += at != 0 ? 1 : 0;
	} while (at != 0);
	t.volume.behind(false);
	auto [now, rest] = since();
	CHECK(nodes >= 2000);
	CHECK_MSG(now == 0 && rest > 0, "a scan is in the class of what is waited for");
	std::string got(size_t{64} * 1024, '\0');
	const auto read = [&](u64 offset) {
		return t.volume.read(big, offset, {reinterpret_cast<u8*>(got.data()), got.size()}, count)
		    .done();
	};
	REQUIRE(read(0));
	std::tie(now, rest) = since();
	CHECK_MSG(now > 0, "a read that is waited for is not in the class SYNC");
	for (u64 i = 1; i < 16; i++) {
		REQUIRE(read(i * got.size()));
	}
	std::tie(now, rest) = since();
	CHECK_MSG(rest > 0, "reading ahead is in the class of what is waited for");

	const auto commit = [&](bool sync) {
		(void)t.volume.create(1, sync ? "s" : "n", kModeFile | 0644, {}, node);
		(void)since();
		Asked call{.step = [&] { return t.volume.sync(node, false); }};
		w.clock.time += 60'000'000'000;
		for (unsigned i = 0; i < 1000; i++) {
			const bool done = sync && t.ask(call);
			(void)t.volume.arrived();
			if (!t.volume.turn(false) && (!sync || done)) {
				break;
			}
		}
		return since();
	};
	std::tie(now, rest) = commit(false);
	CHECK_MSG(now == 0 && rest > 0, "a commit that nobody waits for is in the class SYNC");
	std::tie(now, rest) = commit(true);
	CHECK_MSG(now > 0 && rest == 0, "a SYNC's commit is behind other work");

	(void)t.volume.scrub(true);
	for (unsigned i = 0; i < 20; i++) {
		w.clock.time += 1'000'000'000;
		(void)t.volume.tend(false, true);
	}
	std::tie(now, rest) = since();
	CHECK_MSG(now == 0 && rest > 0, "the scrub is in the class of what is waited for");
	REQUIRE(t.volume.unmount());
	CHECK(whole(w.disk.image()));
}

// A cache that is full of what is not on the disk yet makes a writer wait and fails no write.
KTEST_CASE(kfs_volume, full_cache)
{
	World w(kt_.seed + 13);
	Turns t(w, {.budget = 256});
	REQUIRE(t.volume.mount(false));
	fss::Ino ino = 0;
	REQUIRE(t.volume.create(1, "log", kModeFile | 0644, {}, ino).done());
	const std::string piece = pattern(std::size_t{64} * 1024, 3);
	t.gate.open = 0;
	u64 waited = 0, most = 0, turns = 0;
	for (u64 n = 0; n < 200; n++) {
		u32 count = 0;
		Asked writer{.step = [&] {
			return t.volume.write(ino, n * piece.size(),
			                      {reinterpret_cast<const u8*>(piece.data()), piece.size()}, count);
		}};
		while (!t.ask(writer)) {
			REQUIRE(++turns < 100'000);
			waited++;
			t.gate.open = 1;
			(void)t.volume.arrived();
			(void)t.volume.turn(false);
			t.gate.open = 0;
		}
		REQUIRE(writer.answer.done() && count == piece.size());
		most = std::max(most, t.volume.cache().dirty());
	}
	CHECK(waited > 0 && most <= 256);
	t.gate.open = ~u64{0};
	REQUIRE(t.volume.unmount());
	CHECK(whole(w.disk.image()));
}

// `cache.fault-storm`: 500 threads fault on one page that is not in the cache. The disk is
// asked once for each block, and every thread gets the page.
// LLD-06.4 §4.8: a full volume from which everything is deleted takes as much again at once: who
// writes waits until the room has come back, and does not hear "full". When it is full, it says so.
// Once as callers that wait their turn, once as one that waits where it is.
KTEST_CASE(kfs_volume, room_comes)
{
	for (const bool turns : {true, false}) {
		World w(kt_.seed + 17);
		Turns t(w, {});
		REQUIRE(t.volume.mount(false));
		const std::string piece = pattern(std::size_t{64} * 1024, 5);
		const auto ask = [&](const std::function<fss::Step()>& step) {
			if (!turns) {
				return step();
			}
			Asked a{.step = step};
			for (unsigned n = 0; !t.ask(a); n++) {
				if (n == 100'000) {
					return fss::Step::fail(-1);
				}
				(void)t.volume.arrived();
				(void)t.volume.turn(false);
			}
			return a.answer;
		};
		u64 first = 0;
		for (unsigned round = 0; round < 6; round++) {
			u64 pieces = 0;
			fss::Step s{};
			for (unsigned f = 0; s.done(); f++) {
				fss::Ino ino = 0;
				const std::string name = "f" + std::to_string(f);
				s = ask([&] { return t.volume.create(1, name, kModeFile | 0644, {}, ino); });
				for (u64 n = 0; n < 32 && s.done(); n++) {
					u32 count = 0;
					s = ask([&] {
						return t.volume.write(
						    ino, n * piece.size(),
						    {reinterpret_cast<const u8*>(piece.data()), piece.size()}, count);
					});
					pieces += s.done() ? 1 : 0;
				}
			}
			REQUIRE(s.status == fss::kDeviceFull);
			first = round == 0 ? pieces : first;
			CHECK_MSG(pieces * 10 >= first * 9,
			          "a volume says it is full while its room comes back");
			for (unsigned f = 0;; f++) {
				const std::string name = "f" + std::to_string(f);
				if (!ask([&] { return t.volume.remove(1, name); }).done()) {
					REQUIRE(f > 4);
					break;
				}
			}
		}
		REQUIRE(t.volume.unmount());
		CHECK(whole(w.disk.image()));
	}
}

// Files are made and removed faster than the background has turns: what is deleted does not pile
// up until the volume is full.
KTEST_CASE(kfs_volume, churn)
{
	World w(kt_.seed + 19);
	KfsServer s(w.host(), fss::CacheOptions{});
	REQUIRE(s.volume.mount(false));
	u64 before = 0, least = ~u64{0};
	for (unsigned round = 0; round < 300; round++) {
		for (unsigned i = 0; i < 200; i++) {
			fss::Ino ino = 0;
			REQUIRE(s.volume.create(1, "f", kModeFile | 0644, {}, ino).done());
			REQUIRE(s.volume.remove(1, "f").done());
		}
		(void)s.volume.tend(true);
		kaos_fs_info info{};
		REQUIRE(s.volume.info(info).done());
		before = round == 50 ? info.free_blocks : before;
		least = std::min<u64>(least, round < 50 ? least : info.free_blocks);
	}
	CHECK_MSG(least + 512 >= before, "deleted files pile up");
	REQUIRE(s.volume.unmount());
	CHECK(whole(w.disk.image()));
}

// LLD-06.8 §4.7: a mapping for writing keeps room for its pages that are there, not for the whole
// file; a page for which there is no room is a bus error and never a commit without a place.
KTEST_CASE(kfs_volume, mapped_room)
{
	World w(kt_.seed + 15);
	KfsServer s(w.host(), fss::CacheOptions{.generation = 4});
	REQUIRE(s.volume.mount(false));
	fss::Ino sparse = 0, filler = 0;
	u32 count = 0;
	REQUIRE(s.volume.create(1, "sparse", kModeFile | 0644, {}, sparse).done());
	fss::Change size{};
	size.mask = KAOS_FS_SET_SIZE;
	size.size = u64{1} << 40; // far more than the disk has
	REQUIRE(s.volume.set_stat(sparse, size).done());
	uint64_t first = 0, bytes = 0, memory = 0;
	REQUIRE(s.volume.map(sparse, 0, true, first, bytes, memory).done());
	FakePages::Memory& m = w.kernel.at(memory);

	// The rest of the volume, until it is full.
	REQUIRE(s.volume.create(1, "filler", kModeFile | 0644, {}, filler).done());
	const std::string piece = pattern(std::size_t{64} * 1024, 3);
	u64 at = 0;
	for (;; at += piece.size()) {
		REQUIRE(at < u64{1} << 30);
		const fss::Step step = s.volume.write(
		    filler, at, {reinterpret_cast<const u8*>(piece.data()), piece.size()}, count);
		if (!step.done()) {
			REQUIRE(step.status == fss::kDeviceFull);
			break;
		}
	}
	// Faults one after the other, and every page is stored into. They end with a refusal, and
	// each store before that gets its place.
	u64 stored = 0;
	bool refused = false;
	for (; stored < 512 && !refused; stored++) {
		refused = s.volume.fault(m.value, stored) != Served::Fault::Done;
		if (!refused) {
			REQUIRE(FakePages::store(m, stored, 0, 0x55));
		}
	}
	CHECK_MSG(refused, "a page of a mapping came without room for it");
	CHECK_MSG(s.volume.sync(sparse, false).done(),
	          "a commit had no place for what a mapping stored");
	CHECK(!s.volume.engine().read_only());
	// A volume that is full says so at MAP.
	uint64_t other = 0;
	const fss::Step full = s.volume.map(filler, 0, true, first, bytes, other);
	CHECK_MSG(!full.done() && full.status == fss::kDeviceFull,
	          "MAP promises room that is not there");
	REQUIRE(s.volume.unmount());
}

KTEST_CASE(kfs_volume, fault_storm)
{
	World w(kt_.seed + 14);
	fss::Ino ino = 0;
	const std::string data = pattern(64 * kBlock, 5);
	{
		KfsServer s(w.host(), fss::CacheOptions{});
		REQUIRE(s.volume.mount(false));
		u32 count = 0;
		REQUIRE(s.volume.create(1, "storm", kModeFile | 0644, {}, ino).done());
		REQUIRE(
		    s.volume.write(ino, 0, {reinterpret_cast<const u8*>(data.data()), data.size()}, count)
		        .done());
		REQUIRE(s.volume.unmount());
	}
	Turns t(w, {.generation = 3});
	REQUIRE(t.volume.mount(false));
	kaos_node_info n{};
	REQUIRE(t.volume.stat(ino, n).done()); // the trees' nodes are in memory
	uint64_t first = 0, size = 0, memory = 0;
	REQUIRE(t.volume.map(ino, 0, false, first, size, memory).done());
	const FakePages::Memory& m = w.kernel.at(memory);
	t.gate.open = 0;
	t.gate.reads = 0;
	std::vector<u64> waiting;
	const auto fault = [&](u64 call) {
		(void)t.volume.begin(call);
		const Served::Fault f = t.volume.fault(m.value, 21);
		t.volume.end(call, f != Served::Fault::Later);
		return f;
	};
	for (u64 call = 1; call <= 500; call++) {
		CHECK(fault(call) == Served::Fault::Later);
		waiting.push_back(call);
	}
	CHECK_MSG(t.gate.reads == 1, "the disk is asked again for what is on its way");
	u64 rounds = 0, served = 0;
	while (!waiting.empty()) {
		REQUIRE(++rounds < 100);
		t.gate.open = 1;
		if (t.volume.arrived()) {
			std::erase_if(waiting, [&](u64 call) {
				const Served::Fault f = fault(call);
				served += f == Served::Fault::Done ? 1 : 0;
				return f != Served::Fault::Later;
			});
		}
		(void)t.volume.turn(false);
	}
	CHECK(served == 500);
	CHECK_MSG(t.gate.reads == 1, "the disk is asked again for what is on its way");
	t.gate.open = ~u64{0};
	REQUIRE(t.volume.unmount());
}
