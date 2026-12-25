// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Notices of a KFS volume through the file protocol's library (LLD-06.6 §8): what each operation
// tells, how often a file that is written tells of itself, a picture of a tree that is kept
// from notices alone, and what a hostile side of the ring gets.
#include "../../../system/servers/kfs/volume.hpp"
#include "client.hpp"
#include "fake_pages.hpp"
#include "harness.hpp"
#include "notices.hpp"

#include <chrono>
#include <deque>
#include <kaos/ktest/ktest.hpp>
#include <map>
#include <random>
#include <set>

using namespace kaos::kfs;
using namespace kaos::test;
namespace fss = kaos::fsserver;
namespace fs = kaos::fs;

namespace {

const char* say(const std::string& text)
{
	static std::deque<std::string> kept;
	return kept.emplace_back(text).c_str();
}

constexpr u64 kUnits = 64 * kMiB / 512;
constexpr uint64_t kMs = 1'000'000;

struct World {
	BlockSim disk;
	FakePages kernel;
	TestClock clock;
	std::vector<std::string> lines;

	explicit World(u64 seed) : disk({.units = kUnits, .seed = seed})
	{
		Fs made(disk);
		(void)made.format({.name = "Work"});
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

int32_t watch(KfsClient& c, uint32_t fid, uint32_t flags, uint64_t cookie)
{
	return status_of(c.ask(KAOS_FS_WATCH_CALL, {KfsClient::two(fid, flags), cookie}));
}
uint64_t unwatch(KfsClient& c, uint64_t cookie, uint64_t ino = 0)
{
	const Answer a = c.ask(KAOS_FS_UNWATCH, {cookie, ino});
	return a.tag == KAOS_FS_DONE ? a.words[0] : ~uint64_t{0};
}
int32_t set_attr(KfsClient& c, uint32_t fid, std::string_view name, std::string_view value)
{
	std::string text(name);
	text += value;
	return status_of(c.ask(KAOS_FS_ATTR_WRITE,
	                       {KfsClient::two(fid, kTypeString), 0,
	                        KfsClient::two(uint32_t(name.size()), KAOS_FS_ATTR_TRUNCATE)},
	                       text));
}
uint64_t ino_of(KfsClient& c, uint32_t fid)
{
	kaos_node_info info{};
	return c.stat(fid, info) == 0 ? info.ino : 0;
}
std::string shown(const std::vector<Told>& all)
{
	std::string out;
	for (const Told& t : all) {
		out += " [" + std::to_string(t.opcode) + " c" + std::to_string(t.cookie) + " n" +
		       std::to_string(t.ino) + " d" + std::to_string(t.directory) + " t" +
		       std::to_string(t.to) + " f" + std::to_string(t.fields) + " '" + t.name + "']";
	}
	return out;
}

} // namespace

// `notice.each`: every operation gives exactly §4.1's notices, in order.
KTEST_CASE(kfs_notice, each)
{
	World w(kt_.seed + 1);
	KfsServer s(w.host(), fss::CacheOptions{});
	REQUIRE(s.volume.mount(false));
	KfsClient c(s);
	NoticeEnd ring;
	REQUIRE(ring.open(*s.core, c.badge()));
	const uint32_t kDirFlags = KAOS_FS_WATCH_DIRECTORY, kMake = KAOS_FS_WALK_CREATE;
	REQUIRE(c.walk(0, "a", 1, kAll, kMake | KAOS_FS_WALK_MAKE_DIR).status == 0);
	REQUIRE(c.walk(0, "b", 2, kAll, kMake | KAOS_FS_WALK_MAKE_DIR).status == 0);
	const uint64_t a = ino_of(c, 1), b = ino_of(c, 2);
	REQUIRE(watch(c, 1, kDirFlags, 10) == 0);
	REQUIRE(watch(c, 2, kDirFlags | KAOS_FS_WATCH_CHILDREN, 20) == 0);
	std::vector<Told> got;
	const auto expect = [&](const char* what, const std::vector<Told>& want) {
		got.clear();
		CHECK(ring.drain(got));
		CHECK_MSG(got == want,
		          say(std::string(what) + ": got" + shown(got) + " want" + shown(want)));
	};
	const uint8_t kCreated = KAOS_FS_NOTE_CREATED, kRemoved = KAOS_FS_NOTE_REMOVED,
	              kMoved = KAOS_FS_NOTE_MOVED, kStat = KAOS_FS_NOTE_STAT, kAttr = KAOS_FS_NOTE_ATTR;
	expect("nothing yet", {});

	// Create, link, symlink: `created` to the directory.
	REQUIRE(c.walk(1, "one", 3, kAll, kMake).status == 0);
	const uint64_t one = ino_of(c, 3);
	expect("create",
	       {{.opcode = kCreated, .cookie = 10, .ino = one, .directory = a, .name = "one"}});
	REQUIRE(c.link(3, 2, "also") == 0);
	expect("link",
	       {{.opcode = kCreated, .cookie = 20, .ino = one, .directory = b, .name = "also"}});
	REQUIRE(c.symlink(1, "short", "one") == 0);
	got.clear();
	CHECK(ring.drain(got));
	REQUIRE(got.size() == 1);
	const uint64_t link = got[0].ino;
	CHECK((got[0] ==
	       Told{.opcode = kCreated, .cookie = 10, .ino = link, .directory = a, .name = "short"}));
	REQUIRE(c.walk(1, "sub", 4, kAll, kMake | KAOS_FS_WALK_MAKE_DIR).status == 0);
	const uint64_t sub = ino_of(c, 4);
	expect("mkdir",
	       {{.opcode = kCreated, .cookie = 10, .ino = sub, .directory = a, .name = "sub"}});

	// The node itself is watched too, with a cookie of its own.
	REQUIRE(watch(c, 3, KAOS_FS_WATCH_NAME | KAOS_FS_WATCH_STAT | KAOS_FS_WATCH_ATTR, 30) == 0);
	CHECK(s.core->watches() == 3);

	// Rename in one directory: one `moved`, to the directory once and to the node.
	REQUIRE(c.rename(1, "one", 1, "uno") == 0);
	expect("rename",
	       {{.opcode = kMoved, .cookie = 10, .ino = one, .directory = a, .to = a, .name = "uno"},
	        {.opcode = kMoved, .cookie = 30, .ino = one, .directory = a, .to = a, .name = "uno"}});
	// To another directory: both hear of it.
	REQUIRE(c.rename(1, "uno", 2, "moved") == 0);
	expect(
	    "move",
	    {{.opcode = kMoved, .cookie = 10, .ino = one, .directory = a, .to = b, .name = "moved"},
		 {.opcode = kMoved, .cookie = 20, .ino = one, .directory = a, .to = b, .name = "moved"},
		 {.opcode = kMoved, .cookie = 30, .ino = one, .directory = a, .to = b, .name = "moved"}});
	// Onto an entry that is there: that one is `removed` first.
	REQUIRE(c.walk(1, "victim", 5, kAll, kMake).status == 0);
	const uint64_t victim = ino_of(c, 5);
	REQUIRE(c.close(5) == 0);
	expect("victim",
	       {{.opcode = kCreated, .cookie = 10, .ino = victim, .directory = a, .name = "victim"}});
	REQUIRE(c.rename(2, "moved", 1, "victim") == 0);
	expect(
	    "replace",
	    {{.opcode = kRemoved, .cookie = 10, .ino = victim, .directory = a, .name = "victim"},
		 {.opcode = kMoved, .cookie = 20, .ino = one, .directory = b, .to = a, .name = "victim"},
		 {.opcode = kMoved, .cookie = 10, .ino = one, .directory = b, .to = a, .name = "victim"},
		 {.opcode = kMoved, .cookie = 30, .ino = one, .directory = b, .to = a, .name = "victim"}});

	// Mode and times: `stat` with the fields, to the node; a directory with CHILDREN hears of
	// what is in it.
	REQUIRE(status_of(c.ask(KAOS_FS_SET_STAT, {KfsClient::two(3, KAOS_FS_SET_MODE), 0600})) == 0);
	expect("mode", {{.opcode = kStat, .fields = KAOS_FS_STAT_MODE, .cookie = 30, .ino = one}});
	REQUIRE(c.walk(2, "also", 6).status == 0); // the same node, by its other name's directory
	REQUIRE(c.walk(2, "child", 7, kAll, kMake).status == 0);
	const uint64_t child = ino_of(c, 7);
	expect("child",
	       {{.opcode = kCreated, .cookie = 20, .ino = child, .directory = b, .name = "child"}});
	REQUIRE(c.resize(7, 1000) == 0);
	expect("child's size",
	       {{.opcode = kStat, .fields = KAOS_FS_STAT_SIZE, .cookie = 20, .ino = child}});

	// Attributes: `attribute` with its cause, and `stat` with the change time.
	REQUIRE(set_attr(c, 3, "kind", "x") == 0);
	expect("attribute made",
	       {{.opcode = kAttr,
	         .fields = KAOS_FS_ATTR_CREATED,
	         .cookie = 30,
	         .ino = one,
	         .name = "kind"},
	        {.opcode = kStat, .fields = KAOS_FS_STAT_CHANGE_TIME, .cookie = 30, .ino = one}});
	REQUIRE(set_attr(c, 3, "kind", "y") == 0);
	expect("attribute changed",
	       {{.opcode = kAttr,
	         .fields = KAOS_FS_ATTR_CHANGED,
	         .cookie = 30,
	         .ino = one,
	         .name = "kind"},
	        {.opcode = kStat, .fields = KAOS_FS_STAT_CHANGE_TIME, .cookie = 30, .ino = one}});
	REQUIRE(status_of(c.ask(KAOS_FS_ATTR_REMOVE, {3}, "kind")) == 0);
	expect("attribute removed",
	       {{.opcode = kAttr,
	         .fields = KAOS_FS_ATTR_REMOVED,
	         .cookie = 30,
	         .ino = one,
	         .name = "kind"},
	        {.opcode = kStat, .fields = KAOS_FS_STAT_CHANGE_TIME, .cookie = 30, .ino = one}});
	REQUIRE(set_attr(c, 7, "of a child", "z") == 0);
	expect("a child's attribute",
	       {{.opcode = kAttr,
	         .fields = KAOS_FS_ATTR_CREATED,
	         .cookie = 20,
	         .ino = child,
	         .name = "of a child"},
	        {.opcode = kStat, .fields = KAOS_FS_STAT_CHANGE_TIME, .cookie = 20, .ino = child}});

	// A write: nothing for one who did not ask for more, until the writer closes.
	REQUIRE(c.write(3, 0, "hello") == 0);
	expect("written", {});
	REQUIRE(c.close(6) == 0);
	REQUIRE(c.close(3) == 0);
	expect("the writer closed", {{.opcode = kStat,
	                              .fields = KAOS_FS_STAT_SIZE | KAOS_FS_STAT_MODIFICATION_TIME,
	                              .cookie = 30,
	                              .ino = one}});

	// Remove: to the directory and to the node. The node has another name: its watch stays.
	REQUIRE(c.remove(1, "victim") == 0);
	expect("remove",
	       {{.opcode = kRemoved, .cookie = 10, .ino = one, .directory = a, .name = "victim"},
	        {.opcode = kRemoved, .cookie = 30, .ino = one, .directory = a, .name = "victim"}});
	CHECK(s.core->watches() == 3);
	REQUIRE(c.remove(2, "also") == 0);
	expect("the last name",
	       {{.opcode = kRemoved, .cookie = 20, .ino = one, .directory = b, .name = "also"},
	        {.opcode = kRemoved, .cookie = 30, .ino = one, .directory = b, .name = "also"}});
	CHECK(s.core->watches() == 2); // the watch ended with its node

	// A long name takes more slots, and comes whole.
	const std::string longname(200, 'n');
	REQUIRE(c.walk(1, longname, 8, kAll, kMake).status == 0);
	expect("a long name", {{.opcode = kCreated,
	                        .cookie = 10,
	                        .ino = ino_of(c, 8),
	                        .directory = a,
	                        .name = longname}});

	// Two watches of one node with two cookies: two notices. The same cookie: the flags change.
	REQUIRE(watch(c, 1, kDirFlags, 11) == 0);
	REQUIRE(watch(c, 1, KAOS_FS_WATCH_NAME, 10) == 0);
	CHECK(s.core->watches() == 3);
	REQUIRE(c.remove(1, "short") == 0);
	expect("two cookies",
	       {{.opcode = kRemoved, .cookie = 11, .ino = link, .directory = a, .name = "short"}});
	CHECK(unwatch(c, 11) == 1 && unwatch(c, 11) == 0 && unwatch(c, 10, b) == 0);
	CHECK(unwatch(c, 10, a) == 1 && s.core->watches() == 1);
	REQUIRE(c.remove(1, longname) == 0);
	expect("nobody watches", {});
}

// `notice.stat`: a file that is written for ten seconds tells of itself ten times a second to
// those who ask for it, and now and then to the others.
KTEST_CASE(kfs_notice, stat)
{
	World w(kt_.seed + 2);
	KfsServer s(w.host(), fss::CacheOptions{});
	REQUIRE(s.volume.mount(false));
	KfsClient c(s);
	NoticeEnd ring;
	REQUIRE(ring.open(*s.core, c.badge()));
	REQUIRE(c.walk(0, "log", 1, kAll, KAOS_FS_WALK_CREATE).status == 0);
	const uint64_t node = ino_of(c, 1);
	REQUIRE(watch(c, 1, KAOS_FS_WATCH_STAT | KAOS_FS_WATCH_INTERIM_STAT, 1) == 0);
	REQUIRE(watch(c, 1, KAOS_FS_WATCH_STAT, 2) == 0);
	uint64_t now = 1'000 * kMs;
	s.core->tick(now);
	std::vector<Told> got;
	unsigned eager = 0, patient = 0;
	const auto count = [&] {
		got.clear();
		CHECK(ring.drain(got));
		for (const Told& t : got) {
			CHECK(t.opcode == KAOS_FS_NOTE_STAT && t.ino == node &&
			      (t.fields & KAOS_FS_STAT_SIZE) != 0);
			eager += t.cookie == 1 ? 1 : 0;
			patient += t.cookie == 2 ? 1 : 0;
			// Only one who asked for it hears of a file that is still being written.
			CHECK((t.cookie == 1) == ((t.fields & KAOS_FS_STAT_INTERIM_UPDATE) != 0) ||
			      t.cookie == 1);
		}
	};
	for (unsigned i = 0; i < 5000; i++) { // 2 ms apart
		REQUIRE(c.append(1, "line\n") == 0);
		now += 2 * kMs;
		const uint64_t due = s.core->next_tick();
		CHECK(due != 0 && due <= now + 2000 * kMs);
		s.core->tick(now);
		count();
	}
	CHECK_MSG(eager >= 95 && eager <= 101, say("each write is told: " + std::to_string(eager)));
	CHECK_MSG(patient >= 4 && patient <= 5,
	          say("the patient one heard " + std::to_string(patient)));
	// The last change is told, though nothing more happens: by the timer, or at the close.
	const unsigned eager_before = eager, patient_before = patient;
	REQUIRE(c.append(1, "last\n") == 0);
	count();
	CHECK(eager == eager_before && s.core->next_tick() != 0);
	REQUIRE(c.close(1) == 0);
	count();
	CHECK(patient == patient_before + 1);
	s.core->tick(now + 100 * kMs);
	count();
	CHECK(eager == eager_before + 1 && patient == patient_before + 1);
	CHECK(s.core->next_tick() == 0);
}

// `notice.flood`: a program that watches and does not read. The server makes the same changes while
// its ring is full as while it reads, not 5 % slower. One server and one ring, by turns: two
// servers differ by more than that, only by where their memory is. The fastest round of each
// counts: what else the machine does makes a round slower and never faster.
KTEST_CASE(kfs_notice, flood)
{
	World w(kt_.seed + 6);
	KfsServer s(w.host(), fss::CacheOptions{});
	REQUIRE(s.volume.mount(false));
	KfsClient worker(s), watcher(s);
	NoticeEnd ring;
	REQUIRE(ring.open(*s.core, watcher.badge()));
	REQUIRE(watcher.walk(0, "dir", 1, kAll, KAOS_FS_WALK_CREATE | KAOS_FS_WALK_MAKE_DIR).status ==
	        0);
	REQUIRE(watch(watcher, 1, KAOS_FS_WATCH_DIRECTORY, 1) == 0);
	uint64_t now = kMs;
	bool ok = true;
	const auto round = [&] {
		s.core->tick(now += kMs);
		(void)s.volume.tend(true);
		const auto start = std::chrono::steady_clock::now();
		ok = ok && worker.walk(0, "dir", 1).status == 0;
		for (unsigned i = 0; i < 100; i++) {
			ok = ok && worker.walk(1, "f", 2, kAll, KAOS_FS_WALK_CREATE).status == 0 &&
			     worker.close(2) == 0 && worker.remove(1, "f") == 0;
		}
		ok = ok && worker.close(1) == 0;
		return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	};
	double reads = 1e9, full = 1e9;
	// More turns bring both nearer to what they cost, and a slower server no nearer. Twice is no
	// accident.
	for (unsigned turn = 0; turn < 20 || (turn < 200 && full > reads * 1.05 && full < reads * 2);
	     turn++) {
		std::vector<Told> got;
		for (unsigned i = 0; i < 8; i++) {
			const double took = round();
			got.clear();
			REQUIRE(ring.drain(got));
			reads = i == 0 ? reads : std::min(reads, took); // the first has an overflow to tell
		}
		CHECK(got.size() == 200);
		for (unsigned i = 0; i < 16; i++) {
			const double took = round();
			full = i < 8 ? full : std::min(full, took); // the first fill the ring
		}
		got.clear();
		REQUIRE(ok && ring.drain(got));
		CHECK_MSG(got.size() < std::size_t{8} * 200, "the ring was not full");
	}
	CHECK_MSG(full <= reads * 1.05, say("a program that never reads makes the server slower: " +
	                                    std::to_string(full / reads)));
}

// §4.1: what a program writes through a mapping is told when the commit finds it, to who watches
// the file or its directory, and to a live query that asks for the time.
KTEST_CASE(kfs_notice, mapped)
{
	World w(kt_.seed + 5);
	KfsServer s(w.host(), fss::CacheOptions{});
	REQUIRE(s.volume.mount(false));
	KfsClient c(s);
	NoticeEnd ring;
	REQUIRE(ring.open(*s.core, c.badge()));
	REQUIRE(c.walk(0, "mapped", 1, kAll, KAOS_FS_WALK_CREATE).status == 0);
	REQUIRE(c.write(1, 0, std::string(8192, 'a')) == 0);
	const Answer map =
	    c.ask(KAOS_FS_MAP, {KfsClient::two(1, uint32_t{KAOS_FS_READ} | KAOS_FS_WRITE), 0});
	REQUIRE(map.tag == KAOS_FS_DONE && map.give != 0);
	FakePages::Memory& memory = w.kernel.at(map.give);
	REQUIRE(s.volume.fault(memory.value, 0) == Served::Fault::Done);
	(void)s.volume.tend(true);
	const uint64_t node = ino_of(c, 1);
	REQUIRE(watch(c, 1, KAOS_FS_WATCH_STAT, 1) == 0);
	REQUIRE(watch(c, 0, KAOS_FS_WATCH_CHILDREN, 2) == 0);
	w.clock.time += 100'000'000'000;
	const uint64_t second = uint64_t(w.clock.time / 1'000'000'000);
	const Answer q = c.ask(KAOS_FS_QUERY_CALL, {0, KAOS_FS_QUERY_LIVE, 3},
	                       "last_modified >= " + std::to_string(second));
	REQUIRE(q.tag == KAOS_FS_DONE);
	const Answer first =
	    c.ask(KAOS_FS_QUERY_NEXT, {q.words[0], uint64_t{KAOS_FS_PLACE_IN_AREA} | 4096});
	REQUIRE(first.tag == KAOS_FS_DONE && first.bytes.empty() && (first.words[1] & 1) != 0);
	uint64_t now = 1'000 * kMs;
	const auto told = [&] {
		for (unsigned i = 0; i < 10; i++) {
			s.core->tick(now += 200 * kMs);
		}
		std::vector<Told> got;
		CHECK(ring.drain(got));
		return got;
	};
	(void)told();
	REQUIRE(FakePages::store(memory, 0, 1, '#'));
	CHECK(told().empty()); // nobody knows it yet
	w.clock.time += 1'000'000'000;
	(void)s.volume.tend(true);
	const std::vector<Told> got = told();
	unsigned file = 0, directory = 0, query = 0;
	for (const Told& t : got) {
		CHECK(t.ino == node);
		const bool stat = t.opcode == KAOS_FS_NOTE_STAT && t.kind == KAOS_FS_NOTE_MONITOR &&
		                  (t.fields & KAOS_FS_STAT_MODIFICATION_TIME) != 0;
		file += stat && t.cookie == 1 ? 1 : 0;
		directory += stat && t.cookie == 2 ? 1 : 0;
		query += t.opcode == KAOS_FS_NOTE_CREATED && t.kind == KAOS_FS_NOTE_QUERY &&
		                 t.cookie == 3 && t.name == "mapped"
		             ? 1
					 : 0;
	}
	CHECK_MSG(file == 1 && directory == 1 && query == 1,
	          say("a write by a mapping is told so:" + shown(got)));
}

namespace {

// A picture of a tree that is kept from notices alone (`notice.replay`).
struct Picture {
	KfsServer& server;
	KfsClient& c;
	NoticeEnd& ring;
	std::map<std::pair<uint64_t, std::string>, uint64_t> entries; // directory, name -> node
	std::map<uint64_t, uint32_t> watched;                         // a directory's fid
	uint32_t next_fid = 1000;
	unsigned looks = 0, notices = 0;
	bool ok = true;

	// A directory that the picture has not seen: watch it first, then look at what is in it.
	void learn(uint64_t directory)
	{
		if (watched.contains(directory)) {
			return;
		}
		const uint32_t fid = next_fid++;
		const Answer a = c.ask(KAOS_FS_BY_ID, {KfsClient::two(fid, kAll), directory});
		if (a.tag != KAOS_FS_DONE) {
			return; // it is gone again
		}
		ok = ok && status_of(c.ask(KAOS_FS_WATCH_CALL,
		                           {KfsClient::two(fid, KAOS_FS_WATCH_DIRECTORY), 7})) == 0;
		watched[directory] = fid;
		list(directory);
	}
	void list(uint64_t directory)
	{
		const uint32_t fid = watched[directory];
		std::erase_if(entries, [&](const auto& e) { return e.first.first == directory; });
		for (uint64_t cookie = 0;;) {
			const kaos_fs_completion done = c.ring(KAOS_FS_OP_READDIR, fid, cookie, 8192);
			if (done.status != 0) {
				return; // gone: its removal is on its way
			}
			std::vector<std::pair<std::string, kaos_fs_dirent>> found;
			for (uint32_t at = 0; at < done.count;) {
				kaos_fs_dirent e{};
				std::memcpy(&e, c.theirs.data() + at, sizeof e);
				found.emplace_back(
				    std::string(reinterpret_cast<const char*>(c.theirs.data()) + at + sizeof e,
					            e.name_length),
				    e);
				at += e.size;
			}
			for (const auto& [name, e] : found) {
				entries[{directory, name}] = e.ino;
				if (e.type == 4) { // DT_DIR
					learn(e.ino);
				}
			}
			if (done.value == 0) {
				return;
			}
			cookie = done.value;
		}
	}
	// Something was not told: look again at all that is watched.
	void look_again()
	{
		looks++;
		std::vector<uint64_t> all;
		all.reserve(watched.size());
		for (const auto& [directory, fid] : watched) {
			all.push_back(directory);
		}
		for (const uint64_t directory : all) {
			list(directory);
		}
	}
	void take()
	{
		std::vector<Told> got;
		ok = ok && ring.drain(got);
		for (const Told& t : got) {
			notices++;
			switch (t.opcode) {
			case KAOS_FS_NOTE_OVERFLOW:
				look_again();
				break;
			case KAOS_FS_NOTE_CREATED:
				entries[{t.directory, t.name}] = t.ino;
				learn_if_directory(t.ino);
				break;
			case KAOS_FS_NOTE_REMOVED:
				entries.erase({t.directory, t.name});
				break;
			case KAOS_FS_NOTE_MOVED:
				std::erase_if(entries, [&](const auto& e) {
					return e.first.first == t.directory && e.second == t.ino;
				});
				entries[{t.to, t.name}] = t.ino;
				break;
			default:
				ok = false;
			}
		}
	}
	void learn_if_directory(uint64_t node)
	{
		KfsClient& by = c;
		const uint32_t fid = 900;
		const Answer a = by.ask(KAOS_FS_BY_ID, {KfsClient::two(fid, kAll), node});
		if (a.tag != KAOS_FS_DONE) {
			return;
		}
		kaos_node_info info{};
		std::memcpy(&info, a.bytes.data(), sizeof info);
		(void)by.close(fid);
		if ((info.mode & KAOS_MODE_TYPE) == KAOS_MODE_DIR) {
			learn(node);
		}
	}
};

// The truth: every entry beneath the root, by a walk of the tree.
void truth(KfsClient& c, uint32_t fid, uint64_t directory, uint32_t& next,
           std::map<std::pair<uint64_t, std::string>, uint64_t>& out)
{
	std::vector<std::pair<std::string, kaos_fs_dirent>> found;
	for (uint64_t cookie = 0;;) {
		const kaos_fs_completion done = c.ring(KAOS_FS_OP_READDIR, fid, cookie, 8192);
		if (done.status != 0) {
			return;
		}
		for (uint32_t at = 0; at < done.count;) {
			kaos_fs_dirent e{};
			std::memcpy(&e, c.theirs.data() + at, sizeof e);
			found.emplace_back(
			    std::string(reinterpret_cast<const char*>(c.theirs.data()) + at + sizeof e,
				            e.name_length),
			    e);
			at += e.size;
		}
		if (done.value == 0) {
			break;
		}
		cookie = done.value;
	}
	for (const auto& [name, e] : found) {
		out[{directory, name}] = e.ino;
		if (e.type == 4) {
			const uint32_t sub = next++;
			if (c.walk(fid, name, sub).status == 0) {
				truth(c, sub, e.ino, next, out);
				(void)c.close(sub);
			}
		}
	}
}

} // namespace

// `notice.replay`: a program keeps a picture of a tree from notices alone, and looks again only
// at an overflow; after random changes, with a reader that is often late, the picture is right.
KTEST_CASE(kfs_notice, replay)
{
	// NOLINTNEXTLINE(concurrency-mt-unsafe)
	const bool full = std::getenv("KAOS_NOTICE_FULL") != nullptr;
	const unsigned changes = full ? 100'000 : 6'000;
	World w(kt_.seed + 3);
	KfsServer s(w.host(), fss::CacheOptions{});
	REQUIRE(s.volume.mount(false));
	KfsClient worker(s);                           // makes the changes
	KfsClient watcher(s, kAll, fss::kSessionById); // has the picture
	NoticeEnd ring(64);
	REQUIRE(ring.open(*s.core, watcher.badge()));
	Picture picture{.server = s, .c = watcher, .ring = ring};
	picture.learn(kRootIno);
	std::mt19937_64 rng(kt_.seed + 5);
	const auto pick = [&](size_t n) { return size_t(rng() % n); };
	// The worker's directories: fid 0 is the root; 100.. the others.
	std::vector<uint32_t> dirs{0};
	std::vector<std::pair<uint32_t, std::string>> names; // directory fid, name
	uint32_t made = 0;
	uint64_t now = 1000 * kMs;
	for (unsigned i = 0; i < changes; i++) {
		const size_t what = pick(10);
		const uint32_t in = dirs[pick(dirs.size())];
		if (what < 4 || names.empty()) {
			const std::string name = "f" + std::to_string(made++);
			if (worker.walk(in, name, 50, kAll, KAOS_FS_WALK_CREATE).status == 0) {
				(void)worker.close(50);
				names.emplace_back(in, name);
			}
		} else if (what == 4 && dirs.size() < 12) {
			const std::string name = "d" + std::to_string(made++);
			const uint32_t fid = uint32_t(100 + dirs.size());
			if (worker.walk(in, name, fid, kAll, KAOS_FS_WALK_CREATE | KAOS_FS_WALK_MAKE_DIR)
			        .status == 0) {
				dirs.push_back(fid);
			}
		} else if (what < 8) {
			const size_t at = pick(names.size());
			const std::string name = "r" + std::to_string(made++);
			if (worker.rename(names[at].first, names[at].second, in, name) == 0) {
				names[at] = {in, name};
			}
		} else {
			const size_t at = pick(names.size());
			if (worker.remove(names[at].first, names[at].second) == 0) {
				names.erase(names.begin() + ptrdiff_t(at));
			}
		}
		now += kMs;
		s.core->tick(now);
		if (pick(60) == 0) { // the reader comes late
			picture.take();
		}
	}
	// Until nothing more comes: an overflow is told once the ring has room.
	for (unsigned round = 0; round < 10; round++) {
		picture.take();
		now += kMs;
		s.core->tick(now);
	}
	REQUIRE(picture.ok);
	std::map<std::pair<uint64_t, std::string>, uint64_t> real;
	uint32_t next = 3000;
	truth(worker, 0, kRootIno, next, real);
	CHECK_MSG(picture.entries == real,
	          say("the picture has " + std::to_string(picture.entries.size()) +
	              " entries, the tree " + std::to_string(real.size())));
	// The test asks what it says: notices were lost and told, and most came as notices.
	CHECK(picture.looks > 2 && picture.notices > changes / 10 && real.size() > 20);
}

// Limits, rights, and a hostile other side (`notice.hostile`).
KTEST_CASE(kfs_notice, limits)
{
	World w(kt_.seed + 4);
	KfsServer s(w.host(), fss::CacheOptions{});
	REQUIRE(s.volume.mount(false));
	KfsClient c(s);
	REQUIRE(c.walk(0, "d", 1, kAll, KAOS_FS_WALK_CREATE | KAOS_FS_WALK_MAKE_DIR).status == 0);
	// NOTICES comes first; WATCH needs the right, and flags that there are.
	CHECK(watch(c, 1, KAOS_FS_WATCH_DIRECTORY, 1) == 1000 + KAOS_FS_BAD_REQUEST);
	NoticeEnd ring(16);
	REQUIRE(ring.open(*s.core, c.badge()));
	REQUIRE(c.dup(1, 2, kAll & ~uint32_t{KAOS_FS_WATCH}) == 0);
	CHECK(watch(c, 2, KAOS_FS_WATCH_DIRECTORY, 1) == kRefused);
	CHECK(watch(c, 1, 0, 1) == 1000 + KAOS_FS_BAD_REQUEST);
	CHECK(watch(c, 1, 0x10, 1) == 1000 + KAOS_FS_BAD_REQUEST);
	CHECK(watch(c, 99, KAOS_FS_WATCH_DIRECTORY, 1) == fss::kFileError);
	// kWatches for a session.
	for (uint64_t cookie = 1; cookie <= KAOS_FS_WATCHES_PER_SESSION; cookie++) {
		REQUIRE(watch(c, 1, KAOS_FS_WATCH_DIRECTORY, cookie) == 0);
	}
	CHECK(watch(c, 1, KAOS_FS_WATCH_DIRECTORY, 5000) == fss::kNoMemory);
	CHECK(watch(c, 1, KAOS_FS_WATCH_NAME, 7) == 0); // one that is there: its flags
	for (uint64_t cookie = 2; cookie <= KAOS_FS_WATCHES_PER_SESSION; cookie++) {
		REQUIRE(unwatch(c, cookie) == 1);
	}
	CHECK(s.core->watches() == 1);

	// A program that stops reading: its ring fills once, and it hears of that when it reads.
	for (unsigned i = 0; i < 100; i++) {
		REQUIRE(c.walk(1, "f" + std::to_string(i), 10, kAll, KAOS_FS_WALK_CREATE).status == 0);
		REQUIRE(c.close(10) == 0);
	}
	std::vector<Told> got;
	CHECK(ring.drain(got));
	// 16 slots; a notice with a name has two, and one is kept for the overflow's notice.
	CHECK_MSG(got.size() == 7, say("of a full ring: " + std::to_string(got.size()) + shown(got)));
	s.core->tick(1);
	got.clear();
	CHECK(ring.drain(got));
	REQUIRE(got.size() == 1);
	CHECK(got[0].opcode == KAOS_FS_NOTE_OVERFLOW);
	REQUIRE(c.walk(1, "after", 10, kAll, KAOS_FS_WALK_CREATE).status == 0);
	got.clear();
	CHECK(ring.drain(got) && got.size() == 1 && got[0].name == "after");

	// A client whose cursor is nonsense: the server's side of the ring is broken, and that is
	// all. Others are told as before.
	KfsClient other(s);
	NoticeEnd theirs(16);
	REQUIRE(theirs.open(*s.core, other.badge()));
	REQUIRE(other.walk(0, "d", 1).status == 0);
	REQUIRE(watch(other, 1, KAOS_FS_WATCH_DIRECTORY, 3) == 0);
	const uint64_t nonsense = 0x7777'0000'0000'0000;
	std::memcpy(ring.client() + KAOS_RING_OFF_HEAD, &nonsense, sizeof nonsense);
	for (unsigned i = 0; i < 5; i++) {
		REQUIRE(c.walk(1, "g" + std::to_string(i), 11 + i, kAll, KAOS_FS_WALK_CREATE).status == 0);
	}
	got.clear();
	CHECK(theirs.drain(got) && got.size() == 5);

	// A server whose slots are nonsense: the reader says so, and reads no more.
	REQUIRE(other.walk(1, "h", 20, kAll, KAOS_FS_WALK_CREATE).status == 0);
	kaos_fs_notice bad{};
	bad.opcode = 99;
	bad.slots = 1;
	std::mt19937_64 rng(kt_.seed);
	for (unsigned slot = 0; slot < 16; slot++) {
		std::memcpy(theirs.server() + KAOS_RING_OFF_SLOTS + size_t{64} * slot, &bad, sizeof bad);
	}
	fs::Notice n;
	CHECK(theirs.reader.next(n) == fs::NoticeReader::Broken);
	CHECK(theirs.reader.next(n) == fs::NoticeReader::None && !theirs.reader.attached());

	// A session's end takes its watches.
	const uint32_t before = s.core->watches();
	s.core->badge_gone(other.badge());
	CHECK(s.core->watches() == before - 1);
}
