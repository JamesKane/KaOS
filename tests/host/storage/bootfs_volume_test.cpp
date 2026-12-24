// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.7 §8 `bootfs.same` and the host's part of `bootfs.volume`: images made by the writer,
// served by the vfs's BootVolume behind the server library, and read back by the protocol. And the
// volume of the vfs's own nodes, `/` and `/dev` (LLD-06.2 §4.10), in the same way.
#include "../../../system/servers/vfs/bootfs.hpp"
#include "../../../system/servers/vfs/tree.hpp"
#include "client.hpp"
#include "writer.hpp"

#include <cstdlib>
#include <kaos/ktest/ktest.hpp>
#include <map>
#include <random>
#include <set>

using namespace kaos;
using namespace kaos::test;

namespace {

struct File {
	std::vector<uint8_t> data;
	uint16_t flags = 0;
	std::map<std::string, std::pair<uint32_t, std::vector<uint8_t>>> attrs;
};
using Tree = std::map<std::string, File>;

std::vector<uint8_t> bytes(std::string_view s)
{
	return {s.begin(), s.end()};
}

struct Boot {
	std::vector<uint8_t> image;
	ServerOf<vfs::BootVolume> server;
	std::unique_ptr<ClientOf<ServerOf<vfs::BootVolume>>> c;

	explicit Boot(const Tree& tree)
	{
		bootfs::Writer w;
		for (const auto& [path, f] : tree) {
			if (!w.add_file(path, f.data, f.flags).empty()) {
				std::abort();
			}
			for (const auto& [name, a] : f.attrs) {
				if (!w.add_attr(path, name, a.first, a.second).empty()) {
					std::abort();
				}
			}
		}
		if (!w.write("", image).empty() || !server.volume.open(image, 1234)) {
			std::abort();
		}
		c = std::make_unique<ClientOf<ServerOf<vfs::BootVolume>>>(server);
	}
};

// Every path beneath fid `at`, by READDIR and WALK. A name that is told twice is an error.
void walk_all(kaos::ktest::Context& kt_, Boot& b, uint32_t at, const std::string& prefix,
              std::set<std::string>& files, std::set<std::string>& dirs, uint32_t room)
{
	std::vector<std::string> names;
	REQUIRE(b.c->list(at, names, room) == 0);
	std::set<std::string> once;
	for (const std::string& n : names) {
		if (n == "." || n == "..") {
			continue;
		}
		CHECK_MSG(once.insert(n).second, "a name is told twice");
		const uint32_t fid = at + 1;
		const Walk w = b.c->walk(at, n, fid);
		REQUIRE(w.status == 0 && w.result == KAOS_FS_WALKED_DONE);
		if ((w.info.mode & KAOS_MODE_TYPE) == KAOS_MODE_DIR) {
			CHECK(dirs.insert(prefix + n).second);
			walk_all(kt_, b, fid, prefix + n + "/", files, dirs, room);
		} else {
			CHECK(files.insert(prefix + n).second);
		}
		CHECK(b.c->close(fid) == 0);
	}
}

Tree small()
{
	Tree t;
	t["system/init"] = {.data = bytes("init"), .flags = KAOS_BOOTFS_EXEC};
	t["system/boot/services"] = {.data = bytes("table"), .flags = KAOS_BOOTFS_CONFIG};
	t["system/servers/loader"] = {.data = std::vector<uint8_t>(10'000, 7),
	                              .flags = KAOS_BOOTFS_EXEC};
	t["system/servers/vfs"] = {.data = {}, .flags = KAOS_BOOTFS_EXEC};
	t["system/servers.txt"] = {.data = bytes("beside the directory")};
	t["readme"] = {.data = bytes("hello"),
	               .attrs = {{"BEOS:TYPE", {KAOS_BOOTFS_TYPE_MIME_STRING, bytes("text/plain")}},
	                         {"note", {KAOS_BOOTFS_TYPE_STRING, std::vector<uint8_t>(3000, 'n')}}}};
	t["a/b/c/d"] = {.data = bytes("deep")};
	t["a/b/e"] = {.data = bytes("e")};
	t["a/f"] = {.data = bytes("f")};
	return t;
}

} // namespace

KTEST_CASE(bootfs_volume, listing)
{
	const Tree tree = small();
	Boot b(tree);
	for (const uint32_t room : {4096U, 64U}) { // one entry at a time too
		std::set<std::string> files, dirs;
		walk_all(kt_, b, 0, "", files, dirs, room);
		std::set<std::string> want;
		for (const auto& [path, f] : tree) {
			want.insert(path);
		}
		CHECK(files == want);
		CHECK(dirs == (std::set<std::string>{"system", "system/boot", "system/servers", "a", "a/b",
		                                     "a/b/c"}));
	}
	CHECK(b.server.volume.directories() == 7 && b.server.volume.entries() == tree.size());
}

KTEST_CASE(bootfs_volume, files)
{
	const Tree tree = small();
	Boot b(tree);
	for (const auto& [path, f] : tree) {
		const Walk w = b.c->walk(0, path, 1);
		REQUIRE(w.status == 0 && w.result == KAOS_FS_WALKED_DONE);
		CHECK(w.info.size == f.data.size() && w.info.data_version == 1 && w.info.links == 1 &&
		      w.info.modified == 1234 && w.info.uid == 0);
		CHECK((w.info.mode & 0777) == ((f.flags & KAOS_BOOTFS_EXEC) != 0 ? 0555U : 0444U));
		std::string all, piece;
		for (uint64_t at = 0;; at += piece.size()) {
			REQUIRE(b.c->read(1, at, 4096, piece) == 0);
			if (piece.empty()) {
				break;
			}
			all += piece;
		}
		CHECK(std::vector<uint8_t>(all.begin(), all.end()) == f.data);
		// Its attributes: the list, then each by its name.
		std::map<std::string, std::pair<uint32_t, std::vector<uint8_t>>> got;
		for (uint64_t cookie = 0;;) {
			const Answer a = b.c->ask(KAOS_FS_ATTR_LIST, {1, cookie});
			REQUIRE(a.tag == KAOS_FS_DONE);
			const std::string name(a.bytes.begin(), a.bytes.end());
			if (name.empty()) {
				break;
			}
			std::vector<uint8_t> value;
			for (;;) {
				const Answer r = b.c->ask(KAOS_FS_ATTR_READ, {1, value.size(), 150}, name);
				REQUIRE(r.tag == KAOS_FS_DONE && r.words[0] == a.words[1] &&
				        r.words[1] == a.words[2]);
				if (r.bytes.empty()) {
					break;
				}
				value.insert(value.end(), r.bytes.begin(), r.bytes.end());
			}
			got[name] = {uint32_t(a.words[1]), value};
			cookie = a.words[0];
			if (cookie == 0) {
				break;
			}
		}
		CHECK(got == f.attrs);
		CHECK(((w.info.flags & KAOS_NODE_HAS_ATTRIBUTES) != 0) == !f.attrs.empty());
		CHECK(b.c->close(1) == 0);
	}
}

KTEST_CASE(bootfs_volume, walks)
{
	Boot b(small());
	auto& c = *b.c;
	// A name that is the start of another is not it.
	CHECK(c.walk(0, "sys", 1).status == fsserver::kEntryNotFound);
	CHECK(c.walk(0, "system/servers.txt/x", 1).status == fsserver::kNotADirectory);
	CHECK(c.walk(0, "system/serv", 1).status == fsserver::kEntryNotFound);
	CHECK(c.walk(0, std::string(300, 'x'), 1).status != 0);
	// Up and down again.
	Walk w = c.walk(0, "a/b/c/../../f", 1);
	CHECK(w.status == 0 && w.info.size == 1);
	w = c.walk(0, "a/b/c", 2);
	REQUIRE(w.status == 0);
	const Walk up = c.walk(2, "../..", 3);
	const Walk a = c.walk(0, "a", 4);
	CHECK(up.status == 0 && a.status == 0 && up.info.ino == a.info.ino);
	const Answer path = c.ask(KAOS_FS_PATH, {2});
	CHECK(path.tag == KAOS_FS_DONE && std::string(path.bytes.begin(), path.bytes.end()) == "a/b/c");
	const Walk d = c.walk(0, "a/b/c/d", 5);
	const Answer file = c.ask(KAOS_FS_PATH, {5});
	CHECK(d.status == 0 && std::string(file.bytes.begin(), file.bytes.end()) == "a/b/c/d");
	kaos_fs_info info{};
	const Answer i = c.ask(KAOS_FS_INFO, {});
	REQUIRE(i.tag == KAOS_FS_DONE && i.bytes.size() == sizeof info);
	std::memcpy(&info, i.bytes.data(), sizeof info);
	CHECK(std::string(info.fs_name) == "bootfs" && (info.flags & KAOS_FS_IS_READONLY) != 0 &&
	      info.blocks * 4096 == b.image.size());
}

// The protocol's common part for volumes that cannot be written: every change says so, and
// nothing has changed after it.
KTEST_CASE(bootfs_volume, read_only)
{
	Boot b(small());
	auto& c = *b.c;
	const int32_t ro = fsserver::kReadOnlyDevice;
	CHECK(c.walk(0, "new", 1, kAll, KAOS_FS_WALK_CREATE).status == ro);
	CHECK(c.walk(0, "a/dir", 1, kAll, KAOS_FS_WALK_CREATE | KAOS_FS_WALK_MAKE_DIR).status == ro);
	REQUIRE(c.walk(0, "readme", 1).status == 0);
	REQUIRE(c.walk(0, "a", 2).status == 0);
	CHECK(c.write(1, 0, "x") == ro);
	CHECK(c.append(1, "x") == ro);
	CHECK(c.resize(1, 0) == ro);
	CHECK(c.walk(0, "readme", 3, kAll, KAOS_FS_WALK_TRUNCATE).status == ro);
	CHECK(c.remove(0, "readme") == ro);
	CHECK(c.rename(0, "readme", 2, "moved") == ro);
	CHECK(c.link(1, 2, "again") == ro);
	CHECK(c.symlink(2, "link", "f") == ro);
	CHECK(status_of(c.ask(KAOS_FS_ATTR_REMOVE, {1}, "note")) == ro);
	CHECK(c.sync(1) == 0);
	std::string text;
	CHECK(c.read(1, 0, 100, text) == 0 && text == "hello");
	CHECK(c.close(1) == 0 && c.close(2) == 0);
	(void)c.close(3);
	std::set<std::string> files, dirs;
	walk_all(kt_, b, 0, "", files, dirs, 4096);
	CHECK(files.size() == small().size());
}

KTEST_CASE(bootfs_volume, random)
{
	std::mt19937_64 rng(kt_.seed + 3);
	for (int round = 0; round < 30; round++) {
		// Names from a few letters, so that directories and files have the same beginnings.
		Tree tree;
		std::set<std::string> dirs;
		for (uint64_t n = 1 + rng() % 60; tree.size() < n;) {
			std::string path;
			for (uint64_t depth = 1 + rng() % 4, i = 0; i < depth; i++) {
				path += (i != 0 ? "/" : "") + std::string(1 + rng() % 2, char('a' + rng() % 3));
			}
			// A file may not be where a directory is, nor beneath a file.
			bool fits = dirs.count(path) == 0;
			for (size_t at = path.find('/'); fits && at != std::string::npos;
			     at = path.find('/', at + 1)) {
				fits = tree.count(path.substr(0, at)) == 0;
			}
			if (!fits) {
				continue;
			}
			for (size_t at = path.find('/'); at != std::string::npos; at = path.find('/', at + 1)) {
				dirs.insert(path.substr(0, at));
			}
			tree[path] = {.data = std::vector<uint8_t>(rng() % 9000, uint8_t(rng()))};
		}
		Boot b(tree);
		std::set<std::string> files, found, want;
		walk_all(kt_, b, 0, "", files, found, 64 + uint32_t(rng() % 500));
		for (const auto& [path, f] : tree) {
			want.insert(path);
		}
		REQUIRE(files == want);
		REQUIRE(found == dirs);
	}
}

// ---- The vfs's own nodes ----

namespace {

using Dev = vfs::TreeVolume;

// What the protocol lists beneath `at`, files and directories as one set of paths.
void listed(kaos::ktest::Context& kt_, ClientOf<ServerOf<Dev>>& c, uint32_t at,
            const std::string& prefix, uint32_t room, std::set<std::string>& all)
{
	std::vector<std::string> names;
	REQUIRE(c.list(at, names, room) == 0);
	for (const std::string& n : names) {
		if (n == "." || n == "..") {
			continue;
		}
		CHECK_MSG(all.insert(prefix + n).second, "a name is told twice");
		const Walk w = c.walk(at, n, at + 1);
		REQUIRE(w.status == 0 && w.result == KAOS_FS_WALKED_DONE);
		if ((w.info.mode & KAOS_MODE_TYPE) == KAOS_MODE_DIR) {
			listed(kt_, c, at + 1, prefix + n + "/", room, all);
		}
		CHECK(c.close(at + 1) == 0);
	}
}

} // namespace

KTEST_CASE(tree_volume, nodes)
{
	ServerOf<Dev> server;
	Dev& v = server.volume;
	const fsserver::Ino raw = v.add("disk/virtio/0/raw", KAOS_MODE_DEVICE | 0666U, 5);
	const fsserver::Ino one = v.add("disk/virtio/0/1", KAOS_MODE_DEVICE | 0666U, 6);
	REQUIRE(raw != 0 && one != 0 && raw != one);
	CHECK(v.add("disk/virtio/0/raw", KAOS_MODE_DEVICE | 0666U, 9) == raw); // again: its tag changes
	CHECK(v.add("disk/virtio/0/raw/under", KAOS_MODE_DEVICE | 0666U) ==
	      0);                                                   // a device is no directory
	CHECK(v.add("disk/virtio", KAOS_MODE_DEVICE | 0666U) == 0); // and a directory no device
	CHECK(v.add("", KAOS_MODE_DIR | 0555U) == 0);
	CHECK(v.add("a//b", KAOS_MODE_DIR | 0555U) == 0);
	CHECK(v.add(std::string(300, 'n'), KAOS_MODE_DIR | 0555U) == 0);
	CHECK(v.find("disk/virtio/0/raw") == raw);
	CHECK(v.find("disk/virtio/0/none") == 0);
	CHECK(v.find("") == v.root());
	CHECK(v.path_of(raw) == "disk/virtio/0/raw");
	uint64_t tag = 0;
	CHECK(v.tag(raw, tag) && tag == 9);
	CHECK(v.tag(one, tag) && tag == 6);
	CHECK(!v.tag(999, tag));
	std::map<std::string, uint64_t> each;
	v.each([&](const std::string& path, uint64_t t) { each[path] = t; });
	CHECK((each ==
	       std::map<std::string, uint64_t>{{"disk/virtio/0/raw", 9}, {"disk/virtio/0/1", 6}}));

	CHECK(!v.take_away("disk/virtio")); // it holds something
	CHECK(!v.take_away("nothing"));
	CHECK(!v.take_away(""));
	CHECK(v.take_away("disk/virtio/0/1"));
	CHECK(v.find("disk/virtio/0/1") == 0);
	const fsserver::Ino again = v.add("disk/virtio/0/1", KAOS_MODE_DEVICE | 0666U, 7);
	CHECK(again != 0 && again != one); // a number is not used twice: an old fid finds nothing
	kaos_node_info info{};
	CHECK(!v.stat(one, info).done());
	CHECK(v.stat(again, info).done());
	CHECK((info.mode & KAOS_MODE_TYPE) == KAOS_MODE_DEVICE && info.modified == 0);
}

// By the protocol, while nodes come and go between two pieces of a listing.
KTEST_CASE(tree_volume, listing)
{
	ServerOf<Dev> server;
	Dev& v = server.volume;
	ClientOf<ServerOf<Dev>> c(server);
	std::set<std::string> want;
	for (uint32_t n = 0; n < 40; n++) {
		const std::string path = "class" + std::to_string(n % 4) + "/driver/" + std::to_string(n);
		REQUIRE(v.add(path, KAOS_MODE_DEVICE | 0666U, n + 1) != 0);
		want.insert(path);
	}
	for (uint32_t n = 0; n < 4; n++) {
		want.insert("class" + std::to_string(n));
		want.insert("class" + std::to_string(n) + "/driver");
	}
	for (const uint32_t room : {4096U, 64U}) {
		std::set<std::string> all;
		listed(kt_, c, 0, "", room, all);
		CHECK(all == want);
	}
	// A device has no bytes, cannot be listed, and nothing is made here.
	Walk w = c.walk(0, "class1/driver/5", 1);
	REQUIRE(w.status == 0 && w.result == KAOS_FS_WALKED_DONE);
	CHECK((w.info.mode & KAOS_MODE_TYPE) == KAOS_MODE_DEVICE);
	std::vector<std::string> names;
	CHECK(c.list(1, names, 4096) != 0);
	CHECK(c.close(1) == 0);
	w = c.walk(0, "class1/new", 1, kAll, KAOS_FS_WALK_CREATE);
	CHECK(w.status != 0 || w.result != KAOS_FS_WALKED_DONE);
	// `..` from a directory, and from the root.
	w = c.walk(0, "class2/driver/../..", 1);
	REQUIRE(w.status == 0);
	CHECK(w.result == KAOS_FS_WALKED_DONE && w.info.ino == v.root());
	CHECK(c.close(1) == 0);

	// A listing in pieces of one entry, with a node taken away and one added after each piece:
	// what was there all the time is told once.
	std::set<std::string> steady;
	for (uint32_t n = 0; n < 40; n += 4) {
		steady.insert(std::to_string(n));
	}
	w = c.walk(0, "class0/driver", 1);
	REQUIRE(w.status == 0 && w.result == KAOS_FS_WALKED_DONE);
	std::set<std::string> told;
	uint32_t extra = 100;
	std::string last_added;
	const int32_t r = c.list_each(1, 64, [&](const std::string& n) {
		if (n != "." && n != "..") {
			CHECK_MSG(told.insert(n).second, "a name is told twice");
		}
		if (!last_added.empty()) {
			CHECK(v.take_away("class0/driver/" + last_added));
		}
		last_added = "!" + std::to_string(extra++); // before the others by name
		CHECK(v.add("class0/driver/" + last_added, KAOS_MODE_DEVICE | 0666U, 1) != 0);
	});
	CHECK(r == 0);
	for (const std::string& n : steady) {
		CHECK_MSG(told.contains(n), n.c_str());
	}
	CHECK(c.close(1) == 0);
}
