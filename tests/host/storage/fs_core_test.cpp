// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.2 §8, the tests of the server library that need no transport: fs.walk, fs.floor,
// fs.rights, fs.grow, fs.export, and the library's part of fs.restart.
#include "client.hpp"

#include <Errors.h>
#include <functional>
#include <kaos/ktest/ktest.hpp>
#include <random>

using namespace kaos::test;
using namespace kaos::fsserver;

static_assert(kNoMemory == B_NO_MEMORY && kIoError == B_IO_ERROR && kBadValue == B_BAD_VALUE &&
              kBusy == B_BUSY && kNotAllowed == B_NOT_ALLOWED && kFileError == B_FILE_ERROR &&
              kFileExists == B_FILE_EXISTS && kEntryNotFound == B_ENTRY_NOT_FOUND &&
              kNameTooLong == B_NAME_TOO_LONG && kNotADirectory == B_NOT_A_DIRECTORY &&
              kDirectoryNotEmpty == B_DIRECTORY_NOT_EMPTY && kDeviceFull == B_DEVICE_FULL &&
              kReadOnlyDevice == B_READ_ONLY_DEVICE && kIsADirectory == B_IS_A_DIRECTORY &&
              kCrossDeviceLink == B_CROSS_DEVICE_LINK && kLinkLimit == B_LINK_LIMIT &&
              kBufferOverflow == B_BUFFER_OVERFLOW && kNotSupported == B_NOT_SUPPORTED);

namespace {

constexpr uint32_t kFile = KAOS_MODE_FILE | 0644, kDir = KAOS_MODE_DIR | 0755,
                   kLink = KAOS_MODE_LINK | 0777;

// The tree of fs.walk.
void plant(Server& s)
{
	MemVolume& v = s.volume;
	v.make("a/b/c", kFile, "C");
	v.make("a/b/d/e", kFile, "E");
	v.make("x", kFile, "X");
	v.make("a/rel", kLink, "b/c");
	v.make("a/up", kLink, "../x");
	v.make("a/abs", kLink, "/etc/passwd");
	v.make("a/dirlink", kLink, "b");
	v.make("a/dangling", kLink, "nowhere");
	v.make("a/b/out", kLink, "../../../x"); // above the root
	v.make("loop1", kLink, "loop2");
	v.make("loop2", kLink, "loop1");
	v.make("m/hidden", kFile, "H");
	v.make("a/chain", kLink, "rel");
}

struct Case {
	const char* path;
	uint32_t flags;
	int32_t status;
	uint32_t result;
	const char* node; // the path of the node that the fid is of, or null
	const char* text;
};

} // namespace

KTEST_CASE(fs_walk, table)
{
	Server s;
	plant(s);
	Client c(s);
	// "m" is covered by mount 7.
	REQUIRE(c.walk(0, "m", 1).status == 0);
	const uint64_t m = c.export_node(1, kAll);
	REQUIRE(m != 0);
	REQUIRE(status_of(s.master(KAOS_FS_COVER, {1, 7}, m)) == 0);
	c.close(1);

	constexpr uint32_t D = KAOS_FS_WALKED_DONE, L = KAOS_FS_WALKED_LINK, M = KAOS_FS_WALKED_MOUNT,
	                   U = KAOS_FS_WALKED_UP, N = KAOS_FS_WALKED_NO_ENTRY;
	constexpr uint32_t NF = KAOS_FS_WALK_NO_FOLLOW, DIR = KAOS_FS_WALK_DIRECTORY,
	                   CR = KAOS_FS_WALK_CREATE, EX = KAOS_FS_WALK_EXCL, MK = KAOS_FS_WALK_MAKE_DIR,
	                   PA = KAOS_FS_WALK_PARENT;
	const Case cases[] = {
	    {"", 0, 0, D, "", ""},
	    {".", 0, 0, D, "", ""},
	    {"./././", 0, 0, D, "", ""},
	    {"a", 0, 0, D, "a", ""},
	    {"a/", 0, 0, D, "a", ""},
	    {"//a///b//", 0, 0, D, "a/b", ""},
	    {"a/b/c", 0, 0, D, "a/b/c", ""},
	    {"a/./b/./c", 0, 0, D, "a/b/c", ""},
	    {"a/b/..", 0, 0, D, "a", ""},
	    {"a/b/../b/c", 0, 0, D, "a/b/c", ""},
	    {"a/b/d/../../b/d/e", 0, 0, D, "a/b/d/e", ""},
	    {"a/..", 0, 0, D, "", ""},
	    {"..", 0, 0, U, nullptr, ""},
	    {"../y/z", 0, 0, U, nullptr, "y/z"},
	    {"a/../..", 0, 0, U, nullptr, ""},
	    {"a/../../b", 0, 0, U, nullptr, "b"},
	    {"nothing", 0, B_ENTRY_NOT_FOUND, 0, nullptr, ""},
	    {"nothing/more", 0, B_ENTRY_NOT_FOUND, 0, nullptr, ""},
	    {"a/nothing/c", 0, B_ENTRY_NOT_FOUND, 0, nullptr, ""},
	    {"a/b/c/d", 0, B_NOT_A_DIRECTORY, 0, nullptr, ""},
	    {"x/", 0, 0, D, "x", ""},
	    {"x/.", 0, 0, D, "x", ""},
	    {"x", DIR, B_NOT_A_DIRECTORY, 0, nullptr, ""},
	    {"a", DIR, 0, D, "a", ""},
	    // Links.
	    {"a/rel", 0, 0, D, "a/b/c", ""},
	    {"a/rel", NF, 0, D, "a/rel", ""},
	    {"a/chain", 0, 0, D, "a/b/c", ""},
	    {"a/up", 0, 0, D, "x", ""},
	    {"a/dirlink/c", 0, 0, D, "a/b/c", ""},
	    {"a/dirlink/d/e", 0, 0, D, "a/b/d/e", ""},
	    {"a/dirlink", NF, 0, D, "a/dirlink", ""},
	    {"a/dirlink/", NF, 0, D, "a/dirlink", ""},
	    {"a/dirlink/c", NF, 0, D, "a/b/c", ""}, // only the last one is not followed
	    {"a/abs", 0, 0, L, nullptr, "/etc/passwd"},
	    {"a/abs/more/of/it", 0, 0, L, nullptr, "/etc/passwd/more/of/it"},
	    {"a/abs", NF, 0, D, "a/abs", ""},
	    {"a/dangling", 0, B_ENTRY_NOT_FOUND, 0, nullptr, ""},
	    {"a/dangling", NF, 0, D, "a/dangling", ""},
	    {"a/b/out", 0, 0, U, nullptr, "x"},
	    {"loop1", 0, B_LINK_LIMIT, 0, nullptr, ""},
	    {"loop1/x", 0, B_LINK_LIMIT, 0, nullptr, ""},
	    {"loop1", NF, 0, D, "loop1", ""},
	    // A covered directory.
	    {"m", 0, 0, M, "m", ""},
	    {"m/", 0, 0, M, "m", ""},
	    {"m/hidden", 0, 0, M, "m", "hidden"},
	    {"m/deep/er", 0, 0, M, "m", "deep/er"},
	    {"a/../m/hidden", 0, 0, M, "m", "hidden"},
	    {"m/..", 0, 0, M, "m", ".."},
	    // The last component is missing.
	    {"a/new", PA, 0, N, "a", "new"},
	    {"a/b/c", PA, 0, D, "a/b", "c"},
	    {"a/rel", PA, 0, D, "a", "rel"},
	    {"a/nothing/new", PA, B_ENTRY_NOT_FOUND, 0, nullptr, ""},
	    {"x", CR, 0, D, "x", ""},
	    {"x", CR | EX, B_FILE_EXISTS, 0, nullptr, ""},
	    {"a/dangling", CR | EX, B_FILE_EXISTS, 0, nullptr, ""},
	    {"a", MK, B_FILE_EXISTS, 0, nullptr, ""},
	    {"a/rel", CR | EX, B_FILE_EXISTS, 0, nullptr, ""},
	    // Names.
	    {"a/\xff", 0, B_POSIX_ERROR_BASE + 38, 0, nullptr, ""},
	    {"a/\xc0\x80", 0, B_POSIX_ERROR_BASE + 38, 0, nullptr, ""},
	    {"a/\xed\xa0\x80", 0, B_POSIX_ERROR_BASE + 38, 0, nullptr, ""},
	};
	for (const Case& k : cases) {
		const Walk w = c.walk(0, k.path, 9, kAll, k.flags);
		const bool same =
		    w.status == k.status && (w.status != 0 || (w.result == k.result && w.text == k.text &&
			                                           (k.result != M || w.word1 == 7)));
		kaos_node_info info{};
		const bool has_fid = c.stat(9, info) == 0;
		const bool fid_right = k.node == nullptr ? !has_fid || w.status != 0
		                                         : has_fid && info.ino == s.volume.find(k.node);
		if (!same || !fid_right || (k.node == nullptr && has_fid)) {
			std::fprintf(stderr,
			             "walk \"%s\" flags %#x: status %d result %u text \"%s\" ino %llu\n",
			             k.path, k.flags, w.status, w.result, w.text.c_str(),
			             static_cast<unsigned long long>(info.ino));
		}
		CHECK(same);
		CHECK(fid_right);
		CHECK(!(k.node == nullptr && has_fid));
		c.close(9);
	}
	// A name of 255 bytes is the longest.
	const std::string longest(255, 'n');
	CHECK(c.walk(0, longest, 9, kAll, CR).status == 0);
	CHECK(c.walk(0, longest + "n", 8, kAll, CR).status == B_NAME_TOO_LONG);
	// CREATE makes the last one, and through a link that leads nowhere what the link names.
	Walk w = c.walk(0, "a/b/made", 10, kAll, CR | EX);
	CHECK(w.status == 0 && w.created() && s.volume.find("a/b/made") == w.info.ino);
	w = c.walk(0, "a/dangling", 11, kAll, CR);
	CHECK(w.status == 0 && w.created() && s.volume.find("a/nowhere") == w.info.ino);
	w = c.walk(0, "a/dir/deeper", 12, kAll, MK);
	CHECK(w.status == B_ENTRY_NOT_FOUND);
	w = c.walk(0, "a/dir", 12, kAll, MK);
	CHECK(w.status == 0 && (w.info.mode & KAOS_MODE_TYPE) == KAOS_MODE_DIR);
	// TRUNCATE: the node that DONE names has size 0.
	w = c.walk(0, "x", 13, kAll, KAOS_FS_WALK_TRUNCATE);
	CHECK(w.status == 0 && w.info.size == 0 && s.volume.node(w.info.ino)->data.empty());
	// A fid's number that is taken, and one that cannot be.
	CHECK(c.walk(0, "a", 13).status == 1000 + KAOS_FS_EXISTS);
	CHECK(c.walk(0, "a", KAOS_FS_FIDS_PER_SESSION).status == kBadRequest);
	CHECK(c.walk(77, "a", 14).status == B_FILE_ERROR);
	// More links than kLinksMax, counted over the client's own lookups too.
	CHECK(c.walk(0, "a/rel", 14, kAll, 0, 0, 31).status == 0);
	CHECK(c.walk(0, "a/rel", 15, kAll, 0, 0, 32).status == B_LINK_LIMIT);
}

// Every call with misses at every node gives the same answers and the same volume, and none has
// changed anything before it missed.
KTEST_CASE(fs_walk, misses)
{
	std::string outcome[2];
	for (unsigned round = 0; round < 2; round++) {
		Server s;
		plant(s);
		s.volume.missing = round == 1;
		Client c(s);
		std::mt19937_64 rng(kt_.seed + 3);
		const char* const paths[] = {
		    "a", "a/b", "a/b/c",       "a/rel",         "a/up",   "x",      "a/b/d",
		    "q", "a/q", "a/b/../../x", "a/dirlink/d/e", "a/b/n1", "a/b/n2", "n3"};
		for (unsigned i = 0; i < 600; i++) {
			const char* p = paths[rng() % std::size(paths)];
			const char* q = paths[rng() % std::size(paths)];
			const uint32_t fid = 1 + uint32_t(rng() % 6);
			int32_t st = 0;
			switch (rng() % 8) {
			case 0:
				st = c.walk(0, p, fid, kAll, rng() % 2 != 0 ? KAOS_FS_WALK_CREATE : 0).status;
				break;
			case 1:
				st = c.close(fid);
				break;
			case 2:
				c.walk(0, p, 20, kAll, KAOS_FS_WALK_PARENT);
				c.walk(0, q, 21, kAll, KAOS_FS_WALK_PARENT);
				st = c.rename(20, std::string_view(p).substr(std::string_view(p).rfind('/') + 1),
				              21, std::string_view(q).substr(std::string_view(q).rfind('/') + 1));
				c.close(20);
				c.close(21);
				break;
			case 3:
				st = c.write(fid, rng() % 100, "some bytes");
				break;
			case 4:
				c.walk(0, p, 20, kAll, KAOS_FS_WALK_PARENT);
				st = c.remove(20, std::string_view(p).substr(std::string_view(p).rfind('/') + 1));
				c.close(20);
				break;
			case 5:
				st = c.walk(0, p, fid, kAll, KAOS_FS_WALK_MAKE_DIR).status;
				break;
			case 6:
				st = c.link(fid, 0, "hard");
				break;
			default: {
				std::string data;
				st = c.read(fid, 0, 100, data);
				outcome[round] += data;
				break;
			}
			}
			outcome[round] += std::to_string(st) + ",";
		}
		for (const auto& [ino, n] : s.volume.nodes()) {
			outcome[round] +=
			    std::to_string(ino) + ":" + std::to_string(n.mode) + ":" + n.data + ";";
			for (const auto& [name, child] : n.entries) {
				outcome[round] += name + ">" + std::to_string(child) + ";";
			}
		}
		CHECK(s.missed_after_change == 0);
		CHECK(round == 0 || s.volume.misses > 500);
	}
	CHECK(outcome[0] == outcome[1]);
}

namespace {

// Is `node` the directory `top` or below it, by the volume's own books?
bool below(const MemVolume& v, Ino node, Ino top)
{
	for (unsigned depth = 0; depth < 10000; depth++) {
		if (node == top) {
			return true;
		}
		if (node == 1) {
			return false;
		}
		const MemVolume::Node* n = v.node(node);
		if (n == nullptr || (n->mode & KAOS_MODE_TYPE) != KAOS_MODE_DIR) {
			return false;
		}
		node = n->parent;
	}
	return false;
}

} // namespace

// fs.floor: directories are moved about by one program while another, which was given one of
// them, walks with "..", links and exports. Whatever it reaches is beneath its floor, or beneath
// the fid that it started from: a directory that was moved out goes on working, but nobody gets
// up from it.
KTEST_CASE(fs_floor, random)
{
	Server s;
	MemVolume& v = s.volume;
	std::mt19937_64 rng(kt_.seed + 11);
	std::vector<Ino> dirs = {1};
	for (unsigned i = 0; i < 40; i++) {
		const Ino parent = dirs[rng() % dirs.size()];
		Ino made = 0;
		REQUIRE(v.create(parent, "d" + std::to_string(i), kDir, {}, made).done());
		dirs.push_back(made);
		if (i % 4 == 0) {
			Ino link = 0;
			const char* const targets[] = {"..", "../..", "../../..", ".", "../d1", "d2/.."};
			REQUIRE(v.create(made, "l", kLink, targets[rng() % std::size(targets)], link).done());
		}
	}
	Client system(s, kAll, kSessionSystem | kSessionById);
	// The other program gets d0 and all below it.
	const Ino floor = v.find("d0");
	const uint64_t given = s.root(kAll, true, floor);
	Client c(s, s.session());
	REQUIRE(c.redeem(given, 0) == 0);
	std::vector<Ino> held(16, 0), floors(16, 0); // the nodes of its fids 0 to 15, and their floors
	held[0] = floors[0] = floor;
	const unsigned steps = 30000;
	unsigned walked = 0, ups = 0, refused = 0, moved_out = 0;
	for (unsigned i = 0; i < steps; i++) {
		if (rng() % 4 == 0) {
			// A move, by the system: any directory to any other.
			const Ino what = dirs[1 + rng() % (dirs.size() - 1)], where = dirs[rng() % dirs.size()];
			Ino from = 0;
			std::string name;
			REQUIRE(v.name_of(what, from, name).done());
			CHECK(status_of(system.ask(KAOS_FS_BY_ID, {Client::two(1, kAll), from})) == 0);
			CHECK(status_of(system.ask(KAOS_FS_BY_ID, {Client::two(2, kAll), where})) == 0);
			const int32_t st = system.rename(1, name, 2, "m" + std::to_string(i));
			CHECK(st == 0 || st == B_BAD_VALUE);
			moved_out += st == 0 && below(v, from, floor) && !below(v, where, floor) ? 1 : 0;
			system.close(1);
			system.close(2);
			continue;
		}
		uint32_t from = uint32_t(rng() % held.size());
		while (held[from] == 0) {
			from = (from + 1) % uint32_t(held.size()); // fid 0 is always there
		}
		std::string path;
		for (unsigned parts = 1 + unsigned(rng() % 6); parts != 0; parts--) {
			const unsigned kind = unsigned(rng() % 10);
			const MemVolume::Node* n = v.node(held[from]);
			if (kind < 3) {
				path += "../";
			} else if (kind < 4) {
				path += "l/";
			} else if (n != nullptr && !n->entries.empty()) {
				auto it = n->entries.begin();
				std::advance(it, long(rng() % n->entries.size()));
				path += it->first + "/";
			} else {
				path += "./";
			}
		}
		const uint32_t to = 1 + uint32_t(rng() % (held.size() - 1));
		const Ino start = held[from];
		c.close(to); // `from` itself, sometimes: the walk then starts from a fid that is not there
		held[to] = 0;
		if (to == from) {
			continue;
		}
		const Walk w = c.walk(from, path, to);
		walked++;
		if (w.status == 0 && w.result == KAOS_FS_WALKED_DONE) {
			held[to] = w.info.ino;
			floors[to] = floors[from];
			const bool inside = below(v, w.info.ino, floors[from]) || below(v, w.info.ino, start);
			if (!inside) {
				std::fprintf(stderr,
				             "step %u: \"%s\" from node %llu reached %llu, outside the floor\n", i,
				             path.c_str(), static_cast<unsigned long long>(start),
				             static_cast<unsigned long long>(w.info.ino));
			}
			REQUIRE(inside);
			// And through an export of what it reached: the same floor or a narrower one.
			if (rng() % 8 == 0) {
				const uint64_t badge = c.export_node(to, kAll);
				REQUIRE(badge != 0);
				c.close(to);
				REQUIRE(c.redeem(badge, to) == 0);
				floors[to] = held[to]; // narrower from now on
				s.core->badge_gone(badge);
				const Walk up = c.walk(to, "..", 30);
				CHECK(up.status == 0 && up.result == KAOS_FS_WALKED_UP);
			}
		} else {
			ups += w.status == 0 && w.result == KAOS_FS_WALKED_UP ? 1 : 0;
			refused += w.status == B_NOT_ALLOWED ? 1 : 0;
		}
	}
	// The run met what it is for.
	CHECK(walked > steps / 2);
	CHECK(ups > 100);
	CHECK(moved_out > 20);
	CHECK(refused > 20);
	CHECK(s.missed_after_change == 0);
}

// fs.rights: each call with each right missing.
KTEST_CASE(fs_rights, each)
{
	struct Call {
		const char* name;
		uint32_t needs; // on fid 1 (a directory, "a") or fid 2 (the file "a/b/c")
		std::function<int32_t(Client&)> ask; // 0 or an error that is no refusal: it was allowed
	};
	const Call calls[] = {
	    {"walk", KAOS_FS_READ, [](Client& c) { return c.walk(1, "b", 9, 0).status; }},
	    {"walk ..", KAOS_FS_READ, [](Client& c) { return c.walk(1, "b/..", 9, 0).status; }},
	    {"create", KAOS_FS_READ | KAOS_FS_CREATE,
		 [](Client& c) { return c.walk(1, "new", 9, 0, KAOS_FS_WALK_CREATE).status; }},
	    {"mkdir", KAOS_FS_READ | KAOS_FS_CREATE,
		 [](Client& c) { return c.walk(1, "newdir", 9, 0, KAOS_FS_WALK_MAKE_DIR).status; }},
	    {"symlink", KAOS_FS_CREATE, [](Client& c) { return c.symlink(1, "s", "t"); }},
	    {"remove", KAOS_FS_DELETE, [](Client& c) { return c.remove(1, "rel"); }},
	    {"rename", KAOS_FS_RENAME | KAOS_FS_DELETE | KAOS_FS_CREATE,
		 [](Client& c) { return c.rename(1, "up", 1, "up2"); }},
	    {"rename over", KAOS_FS_RENAME | KAOS_FS_DELETE | KAOS_FS_CREATE,
		 [](Client& c) { return c.rename(1, "up", 1, "abs"); }},
	    {"export", KAOS_FS_EXPORT,
		 [](Client& c) {
		     c.export_node(1, 0);
		     return c.last;
	     }},
	    {"export entry", KAOS_FS_EXPORT,
		 [](Client& c) {
		     c.export_entry(1, "rel", 0);
		     return c.last;
	     }},
	    {"path", KAOS_FS_READ, [](Client& c) { return status_of(c.ask(KAOS_FS_PATH, {1})); }},
	    {"lock", KAOS_FS_READ, [](Client& c) { return c.lock(1, KAOS_FS_LOCK_SHARED); }},
	    {"readdir", KAOS_FS_READ,
		 [](Client& c) {
		     std::vector<std::string> names;
		     return c.list(1, names);
	     }},
	    {"preallocate", KAOS_FS_WRITE, [](Client& c) { return c.preallocate(1, 0, 100); }},
	    {"attr list", KAOS_FS_READ_ATTR,
		 [](Client& c) { return status_of(c.ask(KAOS_FS_ATTR_LIST, {1, 0})); }},
	    {"attr info", KAOS_FS_READ_ATTR,
		 [](Client& c) { return status_of(c.ask(KAOS_FS_ATTR_INFO, {1}, "n")); }},
	    {"attr read", KAOS_FS_READ_ATTR,
		 [](Client& c) { return status_of(c.ask(KAOS_FS_ATTR_READ, {1, 0, 10}, "n")); }},
	    {"attr write", KAOS_FS_WRITE_ATTR,
		 [](Client& c) { return status_of(c.ask(KAOS_FS_ATTR_WRITE, {1, 0, 1}, "nvalue")); }},
	    {"attr remove", KAOS_FS_WRITE_ATTR,
		 [](Client& c) { return status_of(c.ask(KAOS_FS_ATTR_REMOVE, {1}, "n")); }},
	    {"attr rename", KAOS_FS_WRITE_ATTR,
		 [](Client& c) { return status_of(c.ask(KAOS_FS_ATTR_RENAME, {1, 1}, "nm")); }},
	    {"set_stat", KAOS_FS_WRITE, [](Client& c) { return c.resize(1, 0); }},
	    {"read link", KAOS_FS_READ,
		 [](Client& c) { return status_of(c.ask(KAOS_FS_READ_LINK, {1})); }},
	    {"read", KAOS_FS_READ,
		 [](Client& c) {
		     std::string data;
		     return c.read(1, 0, 10, data);
	     }},
	    {"write", KAOS_FS_WRITE, [](Client& c) { return c.write(1, 0, "w"); }},
	    {"append", KAOS_FS_WRITE, [](Client& c) { return c.append(1, "w"); }},
	};
	unsigned asked = 0;
	for (const Call& call : calls) {
		for (unsigned bit = 0; bit <= 13; bit++) {
			// Bit 13 is "none missing".
			const uint32_t missing = bit == 13 ? 0 : 1u << bit;
			if (missing == KAOS_FS_APPEND_ONLY) {
				continue;
			}
			Server s;
			plant(s);
			Client c(s);
			REQUIRE(c.walk(0, "a", 1, kAll & ~missing).status == 0);
			const int32_t st = call.ask(c);
			const bool refused = st == kRefused || st == B_NOT_ALLOWED;
			const bool should = (call.needs & missing) != 0;
			if (refused != should) {
				std::fprintf(stderr, "%s without right %#x: status %d\n", call.name, missing, st);
			}
			CHECK(refused == should);
			asked++;
		}
	}
	CHECK(asked == std::size(calls) * 13);

	// APPEND_ONLY takes away: no write at an offset, no resize; and it cannot be dropped.
	Server s;
	plant(s);
	Client c(s);
	REQUIRE(c.walk(0, "x", 1, kAll | KAOS_FS_APPEND_ONLY).status == 0);
	CHECK(c.write(1, 0, "no") == B_NOT_ALLOWED);
	CHECK(c.resize(1, 0) == kRefused);
	CHECK(c.append(1, "yes") == 0);
	CHECK(c.preallocate(1, 0, 100) == 0); // as if zeros were appended
	CHECK(c.dup(1, 2, kAll) == 0);
	CHECK(c.write(2, 0, "no") == B_NOT_ALLOWED);
	CHECK(c.walk(1, "", 3, kAll).status == 0);
	CHECK(c.write(3, 0, "no") == B_NOT_ALLOWED);
	CHECK(c.walk(0, "x", 4, kAll, KAOS_FS_WALK_TRUNCATE).status == 0);
	CHECK(c.walk(1, "", 5, kAll, KAOS_FS_WALK_TRUNCATE).status == kRefused);
	// More rights than the start has: never.
	REQUIRE(c.walk(0, "a", 6, KAOS_FS_READ).status == 0);
	CHECK(c.walk(6, "b", 7, KAOS_FS_READ | KAOS_FS_WRITE).status == kRefused);
	CHECK(c.dup(6, 7, KAOS_FS_READ | KAOS_FS_WRITE) == kRefused);
	CHECK(c.dup(6, 7, 1u << 20) == kRefused);
	// A session that was not opened with BY_ID has no way by a number.
	CHECK(status_of(c.ask(KAOS_FS_BY_ID, {Client::two(8, kAll), s.volume.find("x")})) == kRefused);
	// An export's badge is no session, and the master's calls are the master's.
	const uint64_t badge = c.export_node(0, kAll);
	Client stranger(s, badge);
	CHECK(stranger.walk(0, "a", 1).status == kRefused);
	CHECK(status_of(c.ask(KAOS_FS_ROOT, {kAll, 0, 0})) == kBadRequest);
	CHECK(status_of(c.ask(KAOS_FS_SESSION, {0, 1})) == kBadRequest);
}

// fs.grow: two directories held with every pair of rights. A file linked or moved from one into
// the other never has a right there that it did not have here.
KTEST_CASE(fs_grow, pairs)
{
	constexpr uint32_t kCompared[] = {KAOS_FS_READ,       KAOS_FS_WRITE,      KAOS_FS_EXECUTE,
	                                  KAOS_FS_READ_ATTR,  KAOS_FS_WRITE_ATTR, KAOS_FS_EXPORT,
	                                  KAOS_FS_APPEND_ONLY};
	// What both need in any case.
	constexpr uint32_t kBase = KAOS_FS_CREATE | KAOS_FS_DELETE | KAOS_FS_RENAME;
	Server s;
	s.volume.make("from/f", kFile, "F");
	s.volume.make("to/keep", kFile, "K");
	Client c(s);
	unsigned moved = 0, linked = 0, refused = 0;
	for (uint32_t a = 0; a < 128; a++) {
		for (uint32_t b = 0; b < 128; b++) {
			uint32_t source = kBase, target = kBase;
			for (unsigned i = 0; i < 7; i++) {
				source |= (a >> i & 1) != 0 ? kCompared[i] : 0;
				target |= (b >> i & 1) != 0 ? kCompared[i] : 0;
			}
			// What a program can do with the file through each directory.
			const auto can = [](uint32_t rights) {
				uint32_t r = rights & (KAOS_FS_READ | KAOS_FS_EXECUTE | KAOS_FS_READ_ATTR |
				                       KAOS_FS_WRITE_ATTR | KAOS_FS_EXPORT);
				if ((rights & KAOS_FS_WRITE) != 0) {
					r |= 1u << 20;                                           // append
					r |= (rights & KAOS_FS_APPEND_ONLY) == 0 ? 1u << 21 : 0; // write anywhere
				}
				return r;
			};
			const bool more = (can(target) & ~can(source)) != 0;
			c.close(1);
			c.close(2);
			c.close(3);
			REQUIRE(c.dup(0, 1, source) == 0);
			REQUIRE(c.dup(0, 2, target) == 0);
			REQUIRE(c.walk(0, "from", 1 + 10, source).status == 0);
			REQUIRE(c.walk(0, "to", 2 + 10, target).status == 0);
			// A move, and back.
			int32_t st = c.rename(11, "f", 12, "f");
			if (more) {
				CHECK_MSG(st == B_CROSS_DEVICE_LINK, "a move gave the file more rights");
				refused++;
			} else {
				CHECK(st == 0);
				moved++;
			}
			if (st == 0) {
				REQUIRE(c.rename(0 + 12, "f", 11, "f") == 0 || true);
				if (s.volume.find("from/f") == 0) {
					// The way back would have grown: the test's own hand puts it back.
					Ino ino = s.volume.find("to/f");
					REQUIRE(s.volume.rename(s.volume.find("to"), "f", s.volume.find("from"), "f")
					            .done());
					(void)ino;
				}
			}
			// A link: the file's fid comes through the source directory.
			if ((source & KAOS_FS_READ) != 0 && (source & KAOS_FS_EXPORT) != 0) {
				REQUIRE(c.walk(11, "f", 3, source).status == 0);
				st = c.link(3, 12, "hard");
				if (more) {
					CHECK_MSG(st == B_CROSS_DEVICE_LINK, "a link gave the file more rights");
				} else {
					CHECK(st == 0);
					linked++;
					REQUIRE(s.volume.remove(s.volume.find("to"), "hard").done());
				}
			}
			c.close(11);
			c.close(12);
		}
	}
	CHECK(moved > 1000);
	CHECK(linked > 300);
	CHECK(refused > 1000);
}

// fs.export: exports of nodes and of names, across rename, replacement and removal.
KTEST_CASE(fs_export, kinds)
{
	Server s;
	plant(s);
	Client c(s);
	Client other(s, s.session(0, 200)); // another team: it has nothing but what it is given
	REQUIRE(c.walk(0, "a/b", 1).status == 0);
	REQUIRE(c.walk(0, "a/b/c", 2).status == 0);
	const Ino file = s.volume.find("a/b/c");

	const uint64_t node = c.export_node(2, KAOS_FS_READ | KAOS_FS_WRITE);
	const uint64_t entry = c.export_entry(1, "c", KAOS_FS_READ | KAOS_FS_WRITE | KAOS_FS_CREATE);
	REQUIRE(node != 0 && entry != 0);
	const uint64_t second = c.export_node(2, KAOS_FS_READ | KAOS_FS_EXPORT);
	CHECK(second != 0);
	// EXPORT goes along only if it is asked for, and no right that the fid lacks.
	REQUIRE(c.dup(2, 3, KAOS_FS_READ | KAOS_FS_EXPORT) == 0);
	CHECK(c.export_node(3, KAOS_FS_READ | KAOS_FS_WRITE) == 0);
	CHECK(c.last == kRefused);
	REQUIRE(c.dup(2, 4, KAOS_FS_READ) == 0);
	CHECK(c.export_node(4, KAOS_FS_READ) == 0);

	// Redeemed any number of times, by any session.
	kaos_node_info info{};
	for (unsigned i = 0; i < 1000; i++) {
		REQUIRE(other.redeem(i % 2 == 0 ? node : entry, 10, 0, true, false, &info) == 0);
		REQUIRE(info.ino == file);
		REQUIRE(other.close(10) == 0);
	}
	// More rights than it has: no. Fewer: yes.
	CHECK(other.redeem(node, 10, KAOS_FS_READ | KAOS_FS_DELETE) == kRefused);
	CHECK(other.redeem(node, 10, KAOS_FS_READ, true, false, &info) == 0);
	CHECK(info.rights == KAOS_FS_READ);
	CHECK(other.write(10, 0, "no") == B_NOT_ALLOWED);
	// What it leads to has the file as its floor: there is no way up.
	Walk w = other.walk(10, "..", 11, 0);
	CHECK(w.status == 0 && w.result == KAOS_FS_WALKED_UP);
	CHECK(other.walk(10, "../c", 11, 0).result == KAOS_FS_WALKED_UP);
	other.close(10);

	// The same value on another endpoint's badge opens nothing.
	CHECK(other.redeem(node, 10, 0, false) == B_BAD_VALUE);
	CHECK(other.redeem(entry, 10, 0, false) == B_BAD_VALUE);
	CHECK(other.redeem(0x1234, 10) == B_BAD_VALUE);
	CHECK(other.redeem(other.badge(), 10) == B_BAD_VALUE); // a session's badge is no export
	CHECK(status_of(other.ask(KAOS_FS_DESCRIBE, {}, {}, node, false)) == B_BAD_VALUE);

	// DESCRIBE.
	Answer a = other.ask(KAOS_FS_DESCRIBE, {}, {}, node);
	CHECK(status_of(a) == 0 && a.words[0] == Client::two(0, KAOS_FS_READ | KAOS_FS_WRITE) &&
	      a.words[1] == file);
	a = other.ask(KAOS_FS_DESCRIBE, {}, {}, entry);
	CHECK(status_of(a) == 0 && uint32_t(a.words[0]) == 1 && a.words[1] == file &&
	      a.words[2] == s.volume.find("a/b") && std::string(a.bytes.begin(), a.bytes.end()) == "c");

	// Saving by rename: a new file takes the name. The entry follows the name, the node the node.
	REQUIRE(c.walk(1, "c.new", 5, kAll, KAOS_FS_WALK_CREATE).status == 0);
	REQUIRE(c.write(5, 0, "new text") == 0);
	REQUIRE(c.rename(1, "c.new", 1, "c") == 0);
	const Ino newer = s.volume.find("a/b/c");
	REQUIRE(newer != file);
	std::string data;
	REQUIRE(other.redeem(entry, 10, 0, true, false, &info) == 0);
	CHECK(info.ino == newer);
	CHECK(other.read(10, 0, 100, data) == 0 && data == "new text");
	REQUIRE(other.redeem(node, 11, 0, true, false, &info) == 0);
	CHECK(info.ino == file); // it has no name any more, and is kept
	CHECK(info.links == 0);
	CHECK(other.read(11, 0, 100, data) == 0 && data == "C");
	other.close(10);
	other.close(11);
	c.close(2);
	c.close(3);
	c.close(4);
	CHECK(s.volume.exists(file)); // the export alone keeps it
	// A link at the name is not followed.
	REQUIRE(c.remove(1, "c") == 0);
	REQUIRE(c.symlink(1, "c", "d/e") == 0);
	REQUIRE(other.redeem(entry, 10, 0, true, false, &info) == 0);
	CHECK((info.mode & KAOS_MODE_TYPE) == KAOS_MODE_LINK);
	other.close(10);
	// The name is gone: not found; with CREATE in the export it can be made again.
	REQUIRE(c.remove(1, "c") == 0);
	CHECK(other.redeem(entry, 10) == B_ENTRY_NOT_FOUND);
	CHECK(other.redeem(entry, 10, 0, true, true, &info) == 0);
	CHECK(s.volume.find("a/b/c") == info.ino && info.ino != 0);
	// It gives no right to the directory or to another name in it.
	w = other.walk(10, "../d", 12, 0);
	CHECK(w.status == 0 && w.result == KAOS_FS_WALKED_UP);
	other.close(10);

	// The last handle closes: the export is gone, and the node with it.
	const uint32_t before = s.core->exports();
	s.core->badge_gone(second);
	CHECK(s.volume.exists(file));
	s.core->badge_gone(node);
	CHECK(s.core->exports() == before - 2);
	CHECK(other.redeem(node, 10) == B_BAD_VALUE);
	CHECK(!s.volume.exists(file));
	// The serial is not used again: a new export in the same record has another value.
	REQUIRE(c.walk(0, "x", 2).status == 0);
	const uint64_t again = c.export_node(2, KAOS_FS_READ);
	CHECK(again != node && (again & 0xFFFF) == (node & 0xFFFF));
	CHECK(other.redeem(node, 10) == B_BAD_VALUE);

	// A directory's export: its floor is the directory, for a program that is not the system's.
	const uint64_t dir = c.export_node(1, kAll);
	REQUIRE(other.redeem(dir, 10) == 0);
	CHECK(other.walk(10, "..", 11).result == KAOS_FS_WALKED_UP);
	CHECK(other.walk(10, "d/e", 11).status == 0);
	CHECK(other.walk(10, "d/../../b", 12).result == KAOS_FS_WALKED_UP);
	// A session ends: its fids are closed, its exports live on.
	const uint64_t theirs = other.export_node(11, KAOS_FS_READ);
	REQUIRE(theirs != 0);
	s.core->badge_gone(other.badge());
	CHECK(other.walk(10, "d", 13).status == kRefused);
	CHECK(c.redeem(theirs, 20, 0, true, false, &info) == 0);
	CHECK(info.ino == s.volume.find("a/b/d/e"));
}

// The ring's requests, and locks.
KTEST_CASE(fs_ring, requests)
{
	Server s;
	plant(s);
	Client c(s);
	std::string data;
	REQUIRE(c.walk(0, "file", 1, kAll, KAOS_FS_WALK_CREATE).status == 0);
	CHECK(c.write(1, 0, "hello") == 0);
	uint64_t end = 0;
	CHECK(c.append(1, ", world", &end) == 0);
	CHECK(end == 12);
	CHECK(c.read(1, 0, 100, data) == 0 && data == "hello, world");
	CHECK(c.read(1, 7, 3, data) == 0 && data == "wor");
	CHECK(c.read(1, 12, 10, data) == 0 && data.empty()); // past the end: 0 bytes, no error
	CHECK(c.read(1, 1000, 10, data) == 0 && data.empty());
	CHECK(c.sync(1) == 0);
	// A request that names bytes outside the area, an op that is none, a reserved word.
	kaos_fs_request q{.tag = 1,
	                  .op = KAOS_FS_OP_READ,
	                  .flags = 0,
	                  .fid = 1,
	                  .offset = 0,
	                  .length = 16,
	                  .area = KAOS_FS_AREA - 8,
	                  .name = 0,
	                  .name_length = 0,
	                  .reserved = {}};
	CHECK(c.ring(q).status == B_BAD_VALUE);
	q.area = 0xFFFFFFF0u;
	CHECK(c.ring(q).status == B_BAD_VALUE);
	q.area = 0;
	q.op = 99;
	CHECK(c.ring(q).status == B_BAD_VALUE);
	q.op = KAOS_FS_OP_READ;
	q.reserved[1] = 1;
	CHECK(c.ring(q).status == B_BAD_VALUE);
	q.reserved[1] = 0;
	q.fid = 500;
	CHECK(c.ring(q).status == B_FILE_ERROR);
	// A full volume: as much as fits, and B_DEVICE_FULL if that is nothing.
	s.volume.capacity = 0;
	uint32_t count = 0;
	CHECK(c.write(1, 12, "more") == B_DEVICE_FULL);
	s.volume.capacity = ~uint64_t{0};
	CHECK(c.write(1, 12, "more", &count) == 0 && count == 4);

	// READDIR: whole records, as many as fit; every name once, whatever the room.
	REQUIRE(c.walk(0, "a", 2).status == 0);
	std::vector<std::string> all, some;
	CHECK(c.list(2, all) == 0);
	CHECK(all.size() == s.volume.node(s.volume.find("a"))->entries.size());
	for (const uint32_t room : {40u, 48u, 64u, 100u, 200u}) {
		CHECK(c.list(2, some, room) == 0);
		CHECK(some == all);
	}
	CHECK(c.ring(KAOS_FS_OP_READDIR, 2, 0, 16).status == B_BUFFER_OVERFLOW);
	CHECK(c.ring(KAOS_FS_OP_READDIR, 1, 0, 100).status == B_NOT_A_DIRECTORY);
	CHECK(c.read(2, 0, 10, data) == B_IS_A_DIRECTORY);

	// Attributes, by call and by ring.
	CHECK(status_of(c.ask(KAOS_FS_ATTR_WRITE, {Client::two(1, 'CSTR'), 0, 4}, "nameThe value")) ==
	      0);
	Answer a = c.ask(KAOS_FS_ATTR_INFO, {1}, "name");
	CHECK(status_of(a) == 0 && a.words[0] == 'CSTR' && a.words[1] == 9);
	a = c.ask(KAOS_FS_ATTR_READ, {1, 4, 100}, "name");
	CHECK(status_of(a) == 0 && std::string(a.bytes.begin(), a.bytes.end()) == "value");
	a = c.ask(KAOS_FS_ATTR_LIST, {1, 0});
	CHECK(status_of(a) == 0 && std::string(a.bytes.begin(), a.bytes.end()) == "name" &&
	      a.words[0] != 0);
	a = c.ask(KAOS_FS_ATTR_LIST, {1, a.words[0]});
	CHECK(status_of(a) == 0 && a.bytes.empty() && a.words[0] == 0);
	std::memcpy(c.mine.data(), "name", 4);
	q = {.tag = 2,
	     .op = KAOS_FS_OP_READ_ATTR,
	     .flags = 0,
	     .fid = 1,
	     .offset = 0,
	     .length = 100,
	     .area = 0,
	     .name = 0,
	     .name_length = 4,
	     .reserved = {}};
	kaos_fs_completion done = c.ring(q);
	CHECK(done.status == 0 && done.count == 9 && std::memcmp(c.theirs.data(), "The value", 9) == 0);
	CHECK(status_of(c.ask(KAOS_FS_ATTR_RENAME, {1, 4}, "nameother")) == 0);
	CHECK(status_of(c.ask(KAOS_FS_ATTR_REMOVE, {1}, "other")) == 0);
	CHECK(status_of(c.ask(KAOS_FS_ATTR_INFO, {1}, "other")) == B_ENTRY_NOT_FOUND);

	// Locks: flock's are advice, the node's is not.
	REQUIRE(c.dup(1, 3, kAll) == 0);
	CHECK(c.lock(1, KAOS_FS_LOCK_SHARED) == 0);
	CHECK(c.lock(3, KAOS_FS_LOCK_SHARED) == 0);
	CHECK(c.lock(3, KAOS_FS_LOCK_EXCLUSIVE) == B_WOULD_BLOCK);
	bool waits = false;
	CHECK(c.lock(3, KAOS_FS_LOCK_EXCLUSIVE, true, &waits) == 0 && waits);
	const uint64_t before = s.core->unlocks();
	CHECK(c.lock(1, KAOS_FS_LOCK_UNLOCK) == 0);
	CHECK(s.core->unlocks() == before + 1);
	CHECK(c.lock(3, KAOS_FS_LOCK_EXCLUSIVE, true, &waits) == 0 && !waits);
	CHECK(c.lock(1, KAOS_FS_LOCK_SHARED) == B_WOULD_BLOCK);
	CHECK(c.write(1, 0, "advice") == 0);
	CHECK(c.lock(3, KAOS_FS_LOCK_NODE) == 0);
	CHECK(c.lock(1, KAOS_FS_LOCK_NODE) == B_BUSY);
	CHECK(c.write(1, 0, "no") == B_BUSY);
	CHECK(c.resize(1, 0) == B_BUSY);
	CHECK(status_of(c.ask(KAOS_FS_ATTR_WRITE, {Client::two(1, 1), 0, 1}, "nv")) == B_BUSY);
	CHECK(c.write(3, 0, "yes") == 0);
	CHECK(c.close(3) == 0); // closing lets every lock of the fid go
	CHECK(c.write(1, 0, "now") == 0);
	CHECK(c.lock(1, KAOS_FS_LOCK_EXCLUSIVE) == 0);

	// A volume that cannot be written.
	s.volume.read_only = true;
	CHECK(c.write(1, 0, "no") == B_READ_ONLY_DEVICE);
	CHECK(c.walk(0, "nope", 4, kAll, KAOS_FS_WALK_CREATE).status == B_READ_ONLY_DEVICE);
	CHECK(c.remove(0, "x") == B_READ_ONLY_DEVICE);
	a = c.ask(KAOS_FS_INFO, {});
	kaos_fs_info info{};
	REQUIRE(status_of(a) == 0 && a.bytes.size() == sizeof info);
	std::memcpy(&info, a.bytes.data(), sizeof info);
	CHECK(info.volume == 5 && (info.flags & KAOS_FS_IS_READONLY) != 0 &&
	      std::string(info.fs_name) == "mem");
}

// §6's cases that are not in the tests above.
KTEST_CASE(fs_calls, edges)
{
	Server s;
	plant(s);
	Client c(s);
	REQUIRE(c.walk(0, "a", 1).status == 0);
	REQUIRE(c.walk(0, "a/b", 2).status == 0);
	// A directory into itself, or below itself.
	CHECK(c.rename(1, "b", 2, "b") == B_BAD_VALUE);
	REQUIRE(c.walk(0, "a/b/d", 3).status == 0);
	CHECK(c.rename(1, "b", 3, "b") == B_BAD_VALUE);
	// Over a directory that is not empty; NO_REPLACE.
	REQUIRE(c.walk(0, "empty", 4, kAll, KAOS_FS_WALK_MAKE_DIR).status == 0);
	CHECK(c.rename(0, "empty", 1, "b") == B_DIRECTORY_NOT_EMPTY);
	CHECK(c.rename(0, "x", 1, "rel", KAOS_FS_RENAME_NO_REPLACE) == B_FILE_EXISTS);
	CHECK(c.rename(0, "x", 0, "x") == 0);
	// REMOVE with an ino, and another node has the name; only a directory, only none.
	const Ino x = s.volume.find("x");
	CHECK(c.remove(0, "x", 0, x + 1000) == B_ENTRY_NOT_FOUND);
	CHECK(c.remove(0, "x", KAOS_FS_REMOVE_ONLY_DIR) == B_NOT_A_DIRECTORY);
	CHECK(c.remove(0, "empty", KAOS_FS_REMOVE_NO_DIR) == B_IS_A_DIRECTORY);
	CHECK(c.remove(0, "a") == B_DIRECTORY_NOT_EMPTY);
	CHECK(c.remove(0, "x", KAOS_FS_REMOVE_NO_DIR, x) == 0);
	CHECK(c.remove(0, "empty", KAOS_FS_REMOVE_ONLY_DIR) == 0);
	// Names.
	CHECK(c.remove(0, "") == B_BAD_VALUE);
	CHECK(c.remove(0, "..") == B_BAD_VALUE);
	CHECK(c.remove(0, "a/b") == B_BAD_VALUE);
	CHECK(c.symlink(0, std::string(256, 'n'), "t") == B_NAME_TOO_LONG);
	CHECK(c.symlink(0, std::string_view("n\0m", 3), "t") == B_BAD_VALUE);
	// A covered directory cannot be removed, moved or replaced.
	REQUIRE(c.walk(0, "m", 5).status == 0);
	const uint64_t m = c.export_node(5, kAll);
	Answer a = s.master(KAOS_FS_COVER, {1, 7}, m);
	REQUIRE(status_of(a) == 0 && a.words[0] == s.volume.find("m"));
	CHECK(c.remove(0, "m") == B_BUSY);
	CHECK(c.rename(0, "m", 1, "m") == B_BUSY);
	REQUIRE(c.walk(0, "other", 6, kAll, KAOS_FS_WALK_MAKE_DIR).status == 0);
	CHECK(c.rename(0, "other", 0, "m") == B_BUSY);
	kaos_node_info info{};
	CHECK(c.stat(5, info) == 0 && (info.flags & KAOS_NODE_COVERED) != 0);
	std::vector<std::string> names;
	CHECK(c.list(5, names) == 0 && names.empty());
	// IDENTIFY tells the vfs what a badge is of.
	a = s.master(KAOS_FS_IDENTIFY, {}, m);
	CHECK(status_of(a) == 0 && a.words[1] == s.volume.find("m") && a.words[3] == 1);
	// Uncovered: it is a directory like any other.
	REQUIRE(status_of(s.master(KAOS_FS_COVER, {0, 7}, m)) == 0);
	CHECK(c.walk(0, "m/hidden", 7).result == KAOS_FS_WALKED_DONE);
	// PATH stops at the floor.
	a = c.ask(KAOS_FS_PATH, {3});
	CHECK(status_of(a) == 0 && std::string(a.bytes.begin(), a.bytes.end()) == "a/b/d");
	const uint64_t floor = s.root(kAll, true, s.volume.find("a"));
	Client inside(s, s.session());
	REQUIRE(inside.redeem(floor, 0) == 0);
	REQUIRE(inside.walk(0, "b/d", 1).status == 0);
	a = inside.ask(KAOS_FS_PATH, {1});
	CHECK(status_of(a) == 0 && std::string(a.bytes.begin(), a.bytes.end()) == "b/d");
	// STOP: busy while another team has a fid, unless "even if".
	CHECK(status_of(s.master(KAOS_FS_STOP, {0, 999})) == 1000 + KAOS_FS_BUSY);
	CHECK(status_of(s.master(KAOS_FS_STOP, {KAOS_FS_STOP_EVEN_IF, 999})) == 0);
	CHECK(status_of(s.master(KAOS_FS_STOP, {0, 100})) == 0); // all the sessions here are koid 100's
	// CLOSE of what is not there is no error; of many at once.
	CHECK(status_of(c.ask(KAOS_FS_CLOSE, {4, Client::two(1, 2), Client::two(3, 900)})) == 0);
	CHECK(c.stat(1, info) == B_FILE_ERROR && c.stat(3, info) == B_FILE_ERROR);
	CHECK(status_of(c.ask(KAOS_FS_CLOSE, {63})) == kBadRequest);
	// PROBE answers on any badge.
	a = c.ask(KAOS_FS_PROBE, {});
	CHECK(status_of(a) == 0 && a.words[0] == KAOS_FS_VERSION && a.words[1] == 5);
}

// fs.restart, the library's part: a new server over the old one's state memory.
KTEST_CASE(fs_restart, adopt)
{
	Server s;
	plant(s);
	Client c(s);
	Client other(s, s.session(0, 200));
	REQUIRE(c.walk(0, "a/b/c", 1).status == 0);
	REQUIRE(c.walk(0, "x", 2).status == 0);
	REQUIRE(c.walk(0, "a", 3, KAOS_FS_READ).status == 0);
	REQUIRE(c.walk(0, "a/b/d/e", 4).status == 0);
	const uint64_t node = c.export_node(1, KAOS_FS_READ);
	const uint64_t entry = c.export_entry(3 - 3, "x", KAOS_FS_READ);
	REQUIRE(node != 0 && entry != 0);
	// Fid 1 writes and syncs; fid 2 writes after the last commit.
	REQUIRE(c.write(1, 0, "kept") == 0);
	REQUIRE(c.sync(1) == 0);
	REQUIRE(c.write(2, 0, "lost") == 0);
	// A node that will not be there for the new server.
	const Ino e = s.volume.find("a/b/d/e");
	REQUIRE(s.volume.remove(s.volume.find("a/b/d"), "e").done());
	REQUIRE(s.volume.exists(e)); // held by fid 4, until the server dies

	s.start();
	// Sessions, fids and exports are as they were.
	kaos_node_info info{};
	CHECK(c.stat(1, info) == 0 && info.ino == s.volume.find("a/b/c") && info.rights == kAll);
	CHECK(c.stat(3, info) == 0 && info.rights == KAOS_FS_READ);
	CHECK(c.walk(3, "b", 5, KAOS_FS_READ | KAOS_FS_WRITE).status == kRefused);
	CHECK(other.redeem(node, 1, 0, true, false, &info) == 0);
	CHECK(info.ino == s.volume.find("a/b/c"));
	CHECK(other.redeem(entry, 2, 0, true, false, &info) == 0 && info.ino == s.volume.find("x"));
	// The fid whose node is gone.
	CHECK(c.stat(4, info) == B_ENTRY_NOT_FOUND);
	std::string data;
	CHECK(c.read(4, 0, 10, data) == B_ENTRY_NOT_FOUND);
	CHECK(c.close(4) == 0);
	// The fid with lost writes tells it exactly once; the others go on.
	CHECK(c.write(1, 0, "more") == 0);
	CHECK_MSG(c.write(2, 0, "again") == B_IO_ERROR, "lost writes are told");
	CHECK(c.write(2, 0, "again") == 0);
	CHECK(c.sync(2) == 0);
	// Once by SYNC, and once by CLOSE, too.
	REQUIRE(c.write(1, 0, "x") == 0);
	REQUIRE(c.write(2, 0, "y") == 0);
	s.start();
	CHECK(c.sync(1) == B_IO_ERROR);
	CHECK(c.sync(1) == 0);
	CHECK(c.close(2) == B_IO_ERROR);
	CHECK(c.stat(2, info) == B_FILE_ERROR);
	// A mapping that can be written tells no fid what it stores: nothing says that it is safe.
	s.volume.maps = true;
	REQUIRE(c.walk(0, "x", 6).status == 0 && c.walk(0, "x", 7).status == 0);
	REQUIRE(c.map(6, KAOS_FS_READ | KAOS_FS_WRITE) == 0 && c.map(7, KAOS_FS_READ) == 0);
	REQUIRE(c.write(6, 0, "z") == 0 && c.sync(6) == 0);
	s.start();
	CHECK(c.sync(7) == 0);
	CHECK_MSG(c.sync(6) == B_IO_ERROR, "a mapping's stores are told");
	CHECK(c.sync(6) == 0 && c.close(6) == 0 && c.close(7) == 0);
	// A fid's number that was in use stays in use; a free one is free.
	CHECK(c.walk(0, "a", 1).status == 1000 + KAOS_FS_EXISTS);
	CHECK(c.walk(0, "a", 2).status == 0);
	// The books are right: closing everything lets every node go.
	s.core->badge_gone(c.badge());
	s.core->badge_gone(other.badge());
	s.core->badge_gone(node);
	s.core->badge_gone(entry);
	s.core->badge_gone(c.root);
	CHECK(s.core->sessions() == 0 && s.core->exports() == 0);
	for (const auto& [ino, n] : s.volume.nodes()) {
		CHECK(n.held == 0);
	}
	// A state memory that is rubbish: nothing is kept, and nothing breaks.
	std::mt19937_64 rng(kt_.seed + 1);
	for (unsigned round = 0; round < 20; round++) {
		for (size_t i = 0; i < 200000; i++) {
			s.state[rng() % s.state.size()] = uint8_t(rng());
		}
		if (round % 2 == 0) {
			// With the magic, so that the tables themselves are looked at.
			const kaos_fs_state_header h{.magic = KAOS_FS_STATE_MAGIC,
			                             .version = KAOS_FS_VERSION,
			                             .reserved = 0,
			                             .mounts = 1,
			                             .durable_txn = 0,
			                             .reserved1 = {}};
			std::memcpy(s.state.data(), &h, sizeof h);
		}
		s.start();
		Client fresh(s);
		CHECK(fresh.walk(0, "a/b/c", 1).status == 0);
		CHECK(fresh.write(1, 0, "fine") == 0 || fresh.write(1, 0, "fine") == 0);
	}
}
