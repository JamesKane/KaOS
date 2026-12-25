// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The file protocol between teams (LLD-06.2 §8): a server over a file system in memory, with the
// library's transport, and clients with the library's session. The client stands in for the vfs:
// it keeps the server's state memory and has the master badge.
#if !defined(__KAOS__)
#include "../../../system/runtime/libroot/os/fd/paths.hpp"
#endif
#include "launches.hpp"
#include "memvolume.hpp"
#include "service_devices.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#if defined(__KAOS__)
#include <dlfcn.h>
#endif
#include <kaos/abi/ipc.h>
#include <kaos/bootfs/bootfs.hpp>
#include <kaos/crash.h>
#include <kaos/deviceclient/disk.hpp>
#include <kaos/fs/namespace.hpp>
#include <kaos/fs/session.hpp>
#include <kaos/fsserver/service.hpp>
#include <kaos/logclient/logclient.hpp>
#include <kaos/service/protocol.h>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace scenario {

using namespace kaos;
using fs::Session;

namespace {

// What the server answers to a badge of `init`'s.
enum : uint64_t { kState = 200, kMaster = 201, kDie = 202, kLetGo = 203 };
constexpr size_t kStatePages = (fsserver::kStateBytes + 4095) / 4096;
constexpr uint32_t kAll = KAOS_FS_RIGHTS & ~uint32_t{KAOS_FS_APPEND_ONLY};
constexpr size_t kLong = 100'000;
constexpr uint32_t kReadWrite = uint32_t{KAOS_FS_READ} | KAOS_FS_WRITE;

char byte_at(size_t i, uint32_t salt = 0)
{
	return char('a' + (i * 7 + i / 251 + salt) % 26);
}
std::string pattern(size_t n, uint32_t salt = 0)
{
	std::string s(n, ' ');
	for (size_t i = 0; i < n; i++) {
		s[i] = byte_at(i, salt);
	}
	return s;
}

// ---- The server ----

// A SYNC of the file "slow" lasts until it is let go, and others are served meanwhile.
struct SlowVolume : test::MemVolume {
	fsserver::Ino slow = 0;
	bool let_go = false;
	bool begin(uint64_t /*call*/) override { return true; }
	fsserver::Step sync(fsserver::Ino ino, bool data_only) override
	{
		return ino == slow && !let_go ? fsserver::Step::missed()
		                              : test::MemVolume::sync(ino, data_only);
	}
};
SlowVolume* g_volume;

bool test_calls(void* self_, service::Ask& ask)
{
	if ((ask.badge & KAOS_BADGE_INIT) == 0) {
		return false;
	}
	auto* const s = static_cast<fsserver::Service*>(self_);
	if (ask.tag == kMaster) {
		ask.give(KAOS_FS_DONE, s->mint(KAOS_FS_BADGE_MASTER), 0);
	} else if (ask.tag == kDie) {
		(void)kcall(KAOS_SYS_DOMAIN_KILL, self().startup.slot(KAOS_SLOT_DOMAIN), 9);
	} else if (ask.tag == kState) {
		ask.answer(KAOS_FS_DONE); // it has it already
	} else if (ask.tag == kLetGo) {
		ask.answer(KAOS_FS_DONE);
		g_volume->let_go = true;
		s->resume();
	}
	return true;
}

// The same tree at every start, with the same numbers.
void serve()
{
	SlowVolume volume;
	g_volume = &volume;
	volume.capacity = uint64_t{64} << 20; // a request may ask for anything
	(void)volume.make("dir/a", KAOS_MODE_FILE | 0644, pattern(kLong));
	volume.slow = volume.make("slow", KAOS_MODE_FILE | 0644, "");
	(void)volume.make("dir/sub/b", KAOS_MODE_FILE | 0644, "b");
	(void)volume.make("dir/link", KAOS_MODE_LINK | 0777, "sub/b");
	(void)volume.make("dir/out", KAOS_MODE_LINK | 0777, "/else/where");
	const Caller me = service::me();
	// Before the state memory is there, nothing is taken.
	service::Mapped state;
	while (state.at == nullptr) {
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_RECV, self().endpoint, 0, 0, 0, 0);
		NEED(r.status == KAOS_OK, r.status);
		service::Ask ask(me.words, r, KAOS_FS_NOT_READY);
		if (ask.kernel) {
			(void)ask.take_token();
		} else if (ask.tag == kState && ask.caps == 1 && (ask.badge & KAOS_BADGE_INIT) != 0 &&
		           state.map(ask.got[0], kStatePages * 4096,
		                     uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE)) {
			ask.answer(KAOS_FS_DONE);
		}
	}
	fsserver::Core core(volume, {reinterpret_cast<uint8_t*>(state.at), fsserver::kStateBytes}, 7);
	core.adopt();
	fsserver::Service service(core, volume, self().endpoint, me);
	service.other = test_calls;
	service.other_self = &service;
	service.run();
}

// ---- The vfs's part ----

struct Server {
	kaos_handle_t init = self().named("service:fs"), master = 0;
	service::Mapped state;

	Server()
	{
		NEED(init != 0, 0);
		NEED(state.make(kStatePages * 4096), 0);
		start();
	}
	// After each start of the server: `init` answers NOT_READY in between.
	void start()
	{
		for (const uint64_t until = now() + 60 * kSecond;; pause_ms(20)) {
			const kaos_handle_t copy = kcall(KAOS_SYS_CAP_COPY, state.memory,
			                                 uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_MAP_WRITE |
			                                     KAOS_RIGHT_GRANT | KAOS_RIGHT_INSPECT)
			                               .r1;
			NEED(copy != 0, 0);
			words()[0] = copy;
			const kaos_sysret r = call(init, kState, 1, 1, now() + 30 * kSecond);
			kaos_handle_t mine = copy;
			service::close(mine);
			if (r.status == KAOS_OK && r.r1 == KAOS_FS_DONE) {
				break;
			}
			NEED(now() < until, r.status);
		}
		if (master == 0) {
			const kaos_sysret r = call(init, kMaster);
			NEED(r.status == KAOS_OK && r.r1 == KAOS_FS_DONE && kaos_meta_recv_caps(r.r2) == 1,
			     r.r1);
			master = words()[0];
		}
	}
	kaos_handle_t session(uint32_t flags = 0) const
	{
		words()[0] = flags;
		words()[1] = koid_of(self().startup.slot(KAOS_SLOT_DOMAIN));
		const kaos_sysret r = call(master, KAOS_FS_SESSION, 2);
		NEED(r.status == KAOS_OK && r.r1 == KAOS_FS_DONE && kaos_meta_recv_caps(r.r2) == 1, r.r1);
		return words()[kaos_meta_words(r.r2) - 1];
	}
	kaos_handle_t root() const
	{
		words()[0] = kAll;
		words()[1] = KAOS_FS_ROOT_NO_FLOOR;
		words()[2] = 0;
		const kaos_sysret r = call(master, KAOS_FS_ROOT, 3);
		NEED(r.status == KAOS_OK && r.r1 == KAOS_FS_DONE && kaos_meta_recv_caps(r.r2) == 1, r.r1);
		return words()[kaos_meta_words(r.r2) - 1];
	}
	// A session with the root as fid 0.
	void open(Session& s) const
	{
		s.adopt(session());
		kaos_handle_t r = root();
		NEED(s.redeem(service::me(), r, 0, kAll, false, nullptr) == 0, 0);
		service::close(r);
	}
	void die()
	{
		const kaos_sysret r = call(init, kDie);
		NEED(r.status == KAOS_CANCELED, r.status);
	}
};

std::span<const std::byte> bytes(const std::string& s)
{
	return {reinterpret_cast<const std::byte*>(s.data()), s.size()};
}
fs::status_t open_file(Session& s, uint32_t from, std::string_view path, uint32_t to,
                       uint32_t flags = 0)
{
	fs::Walked w;
	const fs::status_t r = s.walk(service::me(), from, path, to, kAll, flags, 0644, 0, w);
	return r != 0 ? r : w.result == KAOS_FS_WALKED_DONE ? 0 : fs::status_t(w.result);
}
void write_all(Session& s, uint32_t fid, const std::string& data)
{
	for (size_t at = 0; at < data.size();) {
		size_t done = 0;
		const fs::status_t r = s.write(service::me(), fid, at, bytes(data).subspan(at), done);
		NEED(r == 0 && done != 0, r);
		at += done;
	}
}
std::string read_all(Session& s, uint32_t fid, size_t most = 1 << 22)
{
	std::string out;
	std::vector<std::byte> piece(70'000);
	while (out.size() < most) {
		size_t done = 0;
		const fs::status_t r = s.read(service::me(), fid, out.size(), piece, done);
		NEED(r == 0, r);
		if (done == 0) {
			break;
		}
		out.append(reinterpret_cast<const char*>(piece.data()), done);
	}
	out.resize(std::min(out.size(), most));
	return out;
}

// ---- fs.rings ----

std::atomic<uint32_t> g_done;
Session* g_shared;

void worker(uint64_t n)
{
	Session& s = *g_shared;
	const uint32_t fid = 100 + uint32_t(n);
	const std::string name = "w" + std::to_string(n),
	                  data = pattern(50'000 + n * 9'000, uint32_t(n));
	NEED(open_file(s, 0, name, fid, KAOS_FS_WALK_CREATE) == 0, n);
	for (int round = 0; round < 6; round++) {
		write_all(s, fid, data);
		NEED(read_all(s, fid) == data, n);
		NEED(s.sync(service::me(), fid, false) == 0, n);
	}
	NEED(s.close(service::me(), fid) == 0, n);
	g_done++;
	for (;;) { // a thread of spawn() is one for good
		pause_ms(100'000);
	}
}

// The threads of a session do not wait for each other, not even behind a SYNC.
void syncer(uint64_t fid)
{
	NEED(g_shared->sync(service::me(), uint32_t(fid), false) == 0, fid);
	g_done++;
	for (;;) {
		pause_ms(100'000);
	}
}
void reader(uint64_t fid)
{
	for (int i = 0; i < 20; i++) {
		NEED(read_all(*g_shared, uint32_t(fid)) == pattern(kLong), i);
	}
	g_done++;
	for (;;) {
		pause_ms(100'000);
	}
}
void side_by_side(const Server& server, const std::string& long_path)
{
	Session s;
	server.open(s);
	// A session's first text that does not fit in a message: the rings are opened in between.
	NEED(open_file(s, 0, long_path, 1) == 0 && s.open_pairs() == 1, s.open_pairs());
	NEED(open_file(s, 0, "slow", 2, KAOS_FS_WALK_CREATE) == 0 && open_file(s, 0, "dir/a", 3) == 0,
	     0);
	g_shared = &s;
	g_done = 0;
	NEED(service::spawn(syncer, 2, 20, "files.syncer"), 0);
	pause_ms(20); // most often it is on its way then
	for (int i = 0; i < 2; i++) {
		NEED(service::spawn(reader, 3, 20, "files.reader"), i);
	}
	for (const uint64_t until = now() + 20 * kSecond; g_done != 2; pause_ms(5)) {
		NEED(now() < until, g_done.load());
	}
	NEED(open_file(s, 0, long_path, 4) == 0, 0);
	NEED(call(server.init, kLetGo).status == KAOS_OK, 0);
	for (const uint64_t until = now() + 20 * kSecond; g_done != 3; pause_ms(5)) {
		NEED(now() < until, g_done.load());
	}
	// After a megabyte in whole areas there is a larger one.
	Session copies;
	server.open(copies);
	const std::string much = pattern(3 << 20, 5);
	NEED(open_file(copies, 0, "much", 1, KAOS_FS_WALK_CREATE) == 0, 0);
	write_all(copies, 1, much.substr(0, 500'000));
	NEED(copies.own_region().size() < 200'000, copies.own_region().size());
	write_all(copies, 1, much);
	NEED(read_all(copies, 1) == much && copies.own_region().size() > (1 << 20) &&
	         copies.open_pairs() == 1,
	     copies.own_region().size());
}

void rings()
{
	const Server server;
	Session s;
	server.open(s);
	const Caller me = service::me();
	uint32_t volume = 0;
	NEED(s.probe(me, volume) == 0 && volume == 7, volume);

	// What was there, by the ring.
	NEED(open_file(s, 0, "dir/a", 1) == 0, 0);
	NEED(read_all(s, 1) == pattern(kLong), 0);
	kaos_node_info info{};
	NEED(s.stat(me, 1, info) == 0 && info.size == kLong, info.size);
	fs::Walked w;
	// A link inside the volume is followed here; one that begins at the root is the caller's.
	NEED(open_file(s, 0, "dir/link", 2) == 0 && read_all(s, 2) == "b" && s.close(me, 2) == 0, 0);
	NEED(s.walk(me, 0, "dir/out/more", 2, kAll, 0, 0, 0, w) == 0, 0);
	NEED(w.result == KAOS_FS_WALKED_LINK && w.rest() == "/else/where/more", w.result);

	// New files: more than one request carries, and an append.
	NEED(open_file(s, 0, "new", 3, KAOS_FS_WALK_CREATE | KAOS_FS_WALK_EXCL) == 0, 0);
	const std::string big = pattern(300'000, 3);
	write_all(s, 3, big);
	NEED(read_all(s, 3) == big, 0);
	uint64_t end = 0;
	NEED(s.append(me, 3, bytes("tail"), end) == 0 && end == big.size() + 4, end);
	NEED(read_all(s, 3) == big + "tail", 0);
	NEED(open_file(s, 0, "new", 4, KAOS_FS_WALK_CREATE | KAOS_FS_WALK_EXCL) != 0, 0);

	// Names that do not fit in a message go by the area, and so does a long answer.
	NEED(open_file(s, 0, "deep", 5, KAOS_FS_WALK_MAKE_DIR | KAOS_FS_WALK_CREATE) == 0, 0);
	std::string path = "deep";
	uint32_t at = 5;
	for (int i = 0; i < 12; i++) {
		const std::string name = std::string(200, char('A' + i));
		NEED(open_file(s, at, name, 6, KAOS_FS_WALK_MAKE_DIR | KAOS_FS_WALK_CREATE) == 0, i);
		NEED(s.close(me, at) == 0 && s.dup(me, 6, 5, kAll) == 0 && s.close(me, 6) == 0, i);
		at = 5;
		path += "/" + name;
	}
	NEED(path.size() > KAOS_FS_INLINE, path.size());
	NEED(open_file(s, 0, path, 6) == 0, 0);
	std::vector<char> text(KAOS_FS_PATH_MAX);
	size_t size = 0;
	bool cut = false;
	// PATH tells the end of a path that is too long for a message, and says that it did.
	NEED(s.path(me, 6, text, size, cut) == 0 && cut && size < path.size() &&
	         path.ends_with(std::string_view(text.data(), size)),
	     size);
	NEED(s.path(me, 1, text, size, cut) == 0 && !cut &&
	         std::string_view(text.data(), size) == "dir/a",
	     size);
	NEED(s.symlink(me, 0, "far", "/" + path + "/nothing") == 0, 0);
	NEED(s.walk(me, 0, "far/more", 7, kAll, 0, 0, 0, w) == 0, 0);
	NEED(w.result == KAOS_FS_WALKED_LINK && w.rest() == "/" + path + "/nothing/more", w.text_size);
	NEED(s.close(me, 5) == 0 && s.close(me, 6) == 0, 0);
	side_by_side(server, path);

	// A directory in several pieces: every name once.
	NEED(open_file(s, 0, "many", 8, KAOS_FS_WALK_MAKE_DIR | KAOS_FS_WALK_CREATE) == 0, 0);
	constexpr uint32_t kMany = 700;
	for (uint32_t i = 0; i < kMany; i++) {
		const std::string name = "entry-" + std::to_string(i) + std::string(i % 90, 'x');
		NEED(open_file(s, 8, name, 9, KAOS_FS_WALK_CREATE) == 0 && s.close(me, 9) == 0, i);
	}
	std::vector<bool> seen(kMany);
	uint32_t found = 0, pieces = 0;
	std::vector<std::byte> list(16'384);
	for (uint64_t cookie = 0;; pieces++) {
		size_t done = 0;
		uint64_t next = 0;
		NEED(s.read_dir(me, 8, cookie, list, done, next) == 0, cookie);
		for (size_t p = 0; p < done;) {
			kaos_fs_dirent e{};
			std::memcpy(&e, list.data() + p, sizeof e);
			const std::string name(reinterpret_cast<const char*>(list.data()) + p + sizeof e,
			                       e.name_length);
			if (name != "." && name != "..") {
				const uint32_t n = uint32_t(std::stoul(name.substr(6)));
				NEED(n < kMany && !seen[n], n);
				seen[n] = true;
				found++;
			}
			p += e.size;
		}
		if (next == 0 || done == 0) {
			break;
		}
		cookie = next;
	}
	NEED(found == kMany && pieces >= 2, found);

	// Calls: rename, remove, hard link, attributes, locks, exports.
	NEED(s.rename(me, 0, "new", 8, "moved", 0) == 0, 0);
	NEED(open_file(s, 0, "new", 9) != 0 && open_file(s, 8, "moved", 9) == 0, 0);
	NEED(s.link(me, 9, 0, "again") == 0, 0);
	NEED(s.stat(me, 9, info) == 0 && info.links == 2, info.links);
	NEED(s.remove(me, 8, "moved", 0, 0) == 0, 0);
	NEED(read_all(s, 9) == big + "tail", 0);
	const std::string value = pattern(9'000, 9);
	NEED(s.attr_write(me, 9, "user:note", 'CSTR', 0, bytes(value), true) == 0, 0);
	uint32_t type = 0;
	uint64_t total = 0;
	NEED(s.attr_info(me, 9, "user:note", type, total) == 0 && type == 'CSTR' &&
	         total == value.size(),
	     total);
	std::vector<std::byte> got(value.size());
	size_t done = 0;
	NEED(s.attr_read(me, 9, "user:note", 0, got, done, type, total) == 0 && done == value.size() &&
	         std::memcmp(got.data(), value.data(), done) == 0,
	     done);
	NEED(s.attr_remove(me, 9, "user:note") == 0 &&
	         s.attr_info(me, 9, "user:note", type, total) != 0,
	     0);
	NEED(s.lock(me, 9, KAOS_FS_LOCK_EXCLUSIVE, false) == 0, 0);
	kaos_handle_t exported = 0;
	NEED(s.export_node(me, 9, KAOS_FS_READ, exported) == 0 && exported != 0, 0);
	{
		Session other;
		server.open(other);
		NEED(other.redeem(me, exported, 1, KAOS_FS_READ, false, &info) == 0, 0);
		NEED(info.size == big.size() + 4, info.size);
		NEED(read_all(other, 1) == big + "tail", 0);
		size_t wrote = 0;
		NEED(other.write(me, 1, 0, bytes("no"), wrote) != 0, wrote); // it may read only
		NEED(other.lock(me, 1, KAOS_FS_LOCK_SHARED, false) != 0, 0);
		fs::Described d;
		NEED(other.describe(me, exported, d) == 0 && !d.entry && d.ino == info.ino, d.ino);
	}
	service::close(exported);
	NEED(s.lock(me, 9, KAOS_FS_LOCK_UNLOCK, false) == 0, 0);

	// Threads in one session, each with its own file.
	g_shared = &s;
	g_done = 0;
	constexpr uint32_t kThreads = 4;
	for (uint32_t i = 0; i < kThreads; i++) {
		NEED(service::spawn(worker, i, 20, "files.worker"), i);
	}
	for (const uint64_t until = now() + 100 * kSecond; g_done != kThreads; pause_ms(5)) {
		NEED(now() < until, g_done.load());
	}
}

// ---- A client that writes rubbish in cursors, slots and areas ----

// The writers never sleep: a thread stays on the core where it first woke (LLD-02.5 §4.7), and
// one that shared the server's would write only while the server rests.
constexpr uint32_t kFlippers = 2;
std::atomic<uint32_t> g_flip, g_resting; // g_flip: an odd number while they write
std::span<std::byte> g_region;
std::atomic<uint64_t> g_flips;

void flipper(uint64_t seed)
{
	std::mt19937_64 rng(seed);
	for (uint32_t seen = 0;;) {
		const uint32_t now_ = g_flip.load();
		if (now_ % 2 == 0) {
			if (seen != now_) {
				seen = now_;
				g_resting++;
			}
			continue;
		}
		seen = now_;
		g_flips++;
		// Slots mostly: the server reads them while they change.
		const size_t words = g_region.size() / 8, slots = KAOS_RING_OFF_SLOTS / 8;
		const size_t at = rng() % 8 == 0 ? rng() % words : slots + rng() % 512;
		const uint64_t v = rng() % 4 == 0 ? rng() : rng() % 16;
		__atomic_store_n(reinterpret_cast<uint64_t*>(g_region.data()) + at, v, __ATOMIC_RELAXED);
	}
}

void rubbish()
{
	const Server server;
	Session bad, good;
	server.open(bad);
	server.open(good);
	const Caller me = service::me();
	NEED(open_file(good, 0, "dir/a", 1) == 0 && open_file(bad, 0, "dir/a", 1) == 0, 0);
	for (uint32_t i = 0; i < kFlippers; i++) {
		NEED(service::spawn(flipper, i + 1, 20, "files.flipper"), i);
	}
	bad.patience = 20'000'000;
	std::vector<std::byte> piece(4096);
	uint32_t failed = 0;
	for (uint32_t round = 0; round < 1000; round++) {
		size_t done = 0;
		bad.patience = 0;
		NEED(bad.read(me, 1, 0, piece, done) == 0 && done == piece.size(), round); // new rings
		bad.patience = 20'000'000;
		// The writer has a mapping of its own: the session may drop its one at any time.
		service::Mapped view;
		NEED(view.map(bad.own_memory(), bad.own_region().size(),
		              uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE),
		     round);
		g_region = {view.at, view.size};
		view.at[view.size - 1] = std::byte(round + 1);
		NEED(bad.own_region()[view.size - 1] == std::byte(round + 1), round); // the same pages
		g_flip++;
		for (const uint64_t before = g_flips; g_flips == before;) { // they have seen it
			pause_ms(1);
		}
		// Until the session gives the rings up: the next ones would be other memory.
		for (int i = 0; i < 40; i++) {
			if (bad.read(me, 1, uint64_t(i) * 100, piece, done) != 0) {
				failed++;
				break;
			}
		}
		g_resting = 0;
		g_flip++;
		while (g_resting.load() != kFlippers) {
			pause_ms(1);
		}
		view.drop();
		bad.reset_rings();
		// Nobody else is hurt, and the server's files are what they were.
		NEED(read_all(good, 1, 70'000) == pattern(70'000), round);
		bad.patience = 0; // the machine may be busy
		NEED(bad.stat(me, 1, *std::make_unique<kaos_node_info>()) == 0, round);
	}
	NEED(failed != 0, failed);
	Line() << "rubbish: " << uint64_t{failed} << " requests failed, " << g_flips.load() << " flips";
}

// ---- fs.restart: the transport's part ----

void restart()
{
	Server server;
	Session s;
	server.open(s);
	const Caller me = service::me();
	NEED(open_file(s, 0, "dir/a", 1) == 0, 0);
	NEED(open_file(s, 0, "dir", 2) == 0, 0);
	for (uint32_t round = 0; round < 4; round++) {
		NEED(read_all(s, 1) == pattern(kLong), round);
		// A file that the next server will not have, with writes that it never saw.
		NEED(open_file(s, 0, "made", 3, KAOS_FS_WALK_CREATE) == 0, round);
		write_all(s, 3, "data");
		server.die();
		// Calls wait for the next one; `init` says NOT_READY in between.
		kaos_node_info info{};
		fs::status_t r = 0;
		uint32_t busy = 0;
		server.start();
		while ((r = s.stat(me, 1, info)) != 0) {
			NEED(++busy < 2000, r);
			pause_ms(10);
		}
		NEED(info.size == kLong, info.size);
		// The rings are gone with the server: the read is repeated once.
		std::vector<std::byte> piece(1000);
		size_t done = 0;
		r = s.read(me, 1, 500, piece, done);
		if (r != 0) {
			r = s.read(me, 1, 500, piece, done);
		}
		NEED(r == 0 && done == 1000 && char(piece[0]) == byte_at(500), r);
		// The fid of the file that is gone says so, and can be closed.
		NEED(s.stat(me, 3, info) != 0, round);
		size_t wrote = 0;
		NEED(s.write(me, 3, 0, bytes("more"), wrote) != 0, round);
		(void)s.close(me, 3);
		// The others go on: a walk from a fid of before.
		NEED(open_file(s, 2, "sub/b", 4) == 0 && read_all(s, 4) == "b" && s.close(me, 4) == 0,
		     round);
	}
}

// ---- The vfs (LLD-06.2 §4.10, LLD-06.7) ----

std::optional<fs::Namespace> g_namespace;

// A team has one namespace: its session with a volume is one, and so are its fid numbers.
fs::Namespace& the_namespace()
{
	if (!g_namespace) {
		g_namespace.emplace(self().startup.slot(KAOS_SLOT_VFS));
		const fs::status_t r = g_namespace->load(service::me());
		NEED(r == 0, uint64_t(uint32_t(r)));
	}
	return *g_namespace;
}
// After the vfs's own end: with a badge of the new one. No Space may be left of before.
void renew_namespace()
{
	static kaos_handle_t vfs;
	const Caller me = service::me();
	for (const uint64_t until = now() + 60 * kSecond;; pause_ms(20)) {
		NEED(now() < until, 0);
		g_namespace.reset();
		service::close(vfs);
		if (service::lookup(me, "application/x-vnd.kaos-vfs", now() + kSecond, vfs) ==
		    KAOS_INIT_DONE) {
			g_namespace.emplace(vfs);
			if (g_namespace->load(me) == 0) {
				return;
			}
		}
	}
}

struct Space {
	fs::Namespace& ns = the_namespace();
	Caller me = service::me();

	fs::Fid open(std::string_view path, uint32_t rights = KAOS_FS_READ, uint32_t flags = 0,
	             kaos_node_info* info = nullptr)
	{
		fs::Fid f;
		last = ns.open(me, path, flags, rights, 0644, f, info);
		return f;
	}
	std::vector<std::pair<std::string, uint8_t>> list(fs::Fid dir)
	{
		std::vector<std::pair<std::string, uint8_t>> names;
		std::vector<std::byte> piece(4096);
		Session& s = *ns.session(me, dir.volume);
		for (uint64_t cookie = 0;;) {
			size_t done = 0;
			uint64_t next = 0;
			NEED(s.read_dir(me, dir.number, cookie, piece, done, next) == 0, cookie);
			for (size_t p = 0; p < done;) {
				kaos_fs_dirent e{};
				std::memcpy(&e, piece.data() + p, sizeof e);
				std::string name(reinterpret_cast<const char*>(piece.data()) + p + sizeof e,
				                 e.name_length);
				if (name != "." && name != "..") {
					names.emplace_back(std::move(name), e.type);
				}
				p += e.size;
			}
			if (next == 0 || done == 0) {
				return names;
			}
			cookie = next;
		}
	}
	std::string read(fs::Fid f) { return read_all(*ns.session(me, f.volume), f.number); }
	void close(fs::Fid f) { NEED(ns.close(me, f) == 0, f.number); }
	// Every file beneath `path`, with its bytes.
	void tree(const std::string& path, std::map<std::string, std::string>& files, uint32_t& dirs,
	          bool bytes = true)
	{
		const fs::Fid d = open(path);
		if (!d && !bytes) {
			return; // a device's directory went between the listing and this
		}
		NEED(d, last);
		std::set<std::string> once;
		for (const auto& [name, type] : list(d)) {
			NEED(once.insert(name).second, 0); // told twice
			std::string child = path;
			child.append("/").append(name);
			if (type == KAOS_MODE_DIR >> 12) {
				dirs++;
				tree(child, files, dirs, bytes);
			} else {
				const fs::Fid f = open(child);
				if (!f && !bytes) {
					continue;
				}
				NEED(f, last);
				files[child] = bytes ? read(f) : std::string();
				close(f);
			}
		}
		close(d);
	}
	fs::status_t last = 0;
};

kaos_sysret vfs(uint64_t tag, uint32_t n, uint32_t caps = 0)
{
	return call(self().startup.slot(KAOS_SLOT_VFS), tag, n, caps);
}

// `bootfs.volume`: the image that this was started from, by the protocol; and the mounts.
void vfs_files()
{
	Space s;
	// The image itself, to compare with: the test granted it.
	const kaos_handle_t memory = self().named("bootfs");
	kaos_cap_info i{};
	NEED(kcall(KAOS_SYS_CAP_INFO, memory, reinterpret_cast<uint64_t>(&i)).status == KAOS_OK, 0);
	const uint64_t at = kcall(KAOS_SYS_VM_MAP, self().startup.slot(KAOS_SLOT_DOMAIN), memory, 0,
	                          i.aux0, 0, KAOS_PROT_READ)
	                        .r1;
	bootfs::Bootfs image;
	NEED(at != 0 && bootfs::Bootfs::open({reinterpret_cast<const uint8_t*>(at), i.aux0 * 4096},
	                                     image) == bootfs::BootfsError::Ok,
	     at);

	// `/` holds what is mounted.
	const fs::Fid root = s.open("/");
	NEED(root, s.last);
	std::set<std::string> top;
	for (const auto& [name, type] : s.list(root)) {
		NEED(type == KAOS_MODE_DIR >> 12, type);
		top.insert(name);
	}
	NEED((top == std::set<std::string>{"dev", "system"}), top.size());

	// Every file of the image beneath `system`, and nothing else.
	std::map<std::string, std::string> files;
	uint32_t dirs = 0;
	s.tree("/system", files, dirs);
	uint32_t in_image = 0;
	for (uint32_t n = 0; n < image.count(); n++) {
		const std::string name(image.name(n).data(), image.name(n).size());
		if (name.rfind("system/", 0) != 0) {
			continue;
		}
		in_image++;
		const auto found = files.find("/" + name);
		NEED(found != files.end(), n);
		const bootfs::Bytes data = image.data(n);
		NEED(found->second.size() == data.size() &&
		         std::memcmp(found->second.data(), data.data(), data.size()) == 0,
		     n);
		// Its node, and its attributes.
		kaos_node_info info{};
		const fs::Fid f = s.open("/" + name, uint32_t{KAOS_FS_READ} | KAOS_FS_READ_ATTR, 0, &info);
		NEED(f && info.size == data.size() && info.volume == KAOS_VOLUME_BOOTFS, info.volume);
		const bool runs = (info.mode & 0111) != 0;
		NEED(runs == ((image.entry(n).flags & KAOS_BOOTFS_EXEC) != 0), info.mode);
		Session& session = *s.ns.session(s.me, f.volume);
		for (uint32_t a = 0; a < image.attr_count(n); a++) {
			const bootfs::AttrView want = image.attr_at(n, a);
			std::vector<std::byte> value(want.value.size() + 1);
			size_t done = 0;
			uint32_t type = 0;
			uint64_t size = 0;
			NEED(session.attr_read(s.me, f.number, {want.name.data(), want.name.size()}, 0, value,
			                       done, type, size) == 0,
			     a);
			NEED(type == want.type && done == want.value.size() &&
			         std::memcmp(value.data(), want.value.data(), done) == 0,
			     a);
		}
		// Its pages are the image's own (LLD-06.7 §4), to read and not to write.
		uint64_t first = 0, size = 0;
		kaos_handle_t pages = 0;
		if (!data.empty()) {
			NEED(session.map(s.me, f.number, KAOS_FS_READ, data.size() - 1, first, size, pages) ==
			             0 &&
			         first == 0 && size == bootfs::round_up_page(data.size()),
			     n);
			const kaos_sysret view = kcall(KAOS_SYS_VM_MAP, self().startup.slot(KAOS_SLOT_DOMAIN),
			                               pages, 0, size / 4096, 0, KAOS_PROT_READ);
			NEED(view.status == KAOS_OK && std::memcmp(reinterpret_cast<const void*>(view.r1),
			                                           data.data(), data.size()) == 0,
			     n);
			NEED(kcall(KAOS_SYS_VM_MAP, self().startup.slot(KAOS_SLOT_DOMAIN), pages, 0, 1, 0,
			           uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE)
			             .status != KAOS_OK,
			     n);
			(void)kcall(KAOS_SYS_VM_UNMAP, self().startup.slot(KAOS_SLOT_DOMAIN), view.r1,
			            size / 4096);
			service::close(pages);
		}
		// Behind the end it is told what there is, as KFS does.
		NEED(session.map(s.me, f.number, KAOS_FS_READ, data.size() + 8192, first, size, pages) ==
		             0 &&
		         first == 0 && size >= data.size() && pages != 0,
		     n);
		service::close(pages);
		s.close(f);
	}
	NEED(files.size() == in_image && in_image >= 3 && dirs >= 2, files.size());

	// Up and down across the mounts.
	kaos_node_info a{}, b{};
	fs::Fid f = s.open("/system/..", KAOS_FS_READ, 0, &a);
	NEED(f && a.volume == KAOS_VOLUME_ROOT, s.last);
	s.close(f);
	f = s.open("/..", KAOS_FS_READ, 0, &b); // above the root is the root
	NEED(f && b.ino == a.ino && b.volume == a.volume, s.last);
	s.close(f);
	f = s.open("/dev/../system/boot/../../system/boot/services", KAOS_FS_READ, 0, &a);
	NEED(f && a.volume == KAOS_VOLUME_BOOTFS && a.size != 0, s.last);
	NEED(s.read(f) == files["/system/boot/services"], 0);
	s.close(f);
	f = s.open("/system", KAOS_FS_READ, 0, &a); // a mounted directory is what is mounted
	NEED(f && a.volume == KAOS_VOLUME_BOOTFS, a.volume);
	s.close(f);
	NEED(!s.open("/system/nothing") && s.last != 0, s.last);
	NEED(!s.open("/nothing/at/all"), 0);
	NEED(!s.open("/system/new", kAll, KAOS_FS_WALK_CREATE), 0);
	NEED(!s.open("/new", kAll, KAOS_FS_WALK_CREATE | KAOS_FS_WALK_MAKE_DIR), 0);

	// The volumes.
	std::vector<std::string> names;
	for (uint64_t cursor = 0;;) {
		words()[0] = cursor;
		const kaos_sysret r = vfs(KAOS_VFS_VOLUMES, 1);
		NEED(r.status == KAOS_OK && r.r1 == KAOS_FS_DONE, r.r1);
		kaos_fs_info info{};
		std::memcpy(&info, &words()[3], sizeof info);
		NEED(info.volume == words()[1] && info.volume == names.size() + 1, info.volume);
		names.emplace_back(info.volume_name);
		cursor = words()[0];
		if (cursor == 0) {
			break;
		}
	}
	NEED((names == std::vector<std::string>{"root", "dev", "bootfs"}), names.size());

	// A team that this one starts gets no more than it is given, and never more than this has.
	words()[0] = 0;
	words()[1] = 77;
	kaos_sysret r = vfs(KAOS_VFS_SESSION, 2);
	NEED(r.status == KAOS_OK && r.r1 == KAOS_FS_DONE && kaos_meta_recv_caps(r.r2) == 1, r.r1);
	kaos_handle_t child = words()[0];
	const auto as_child = [&](uint64_t tag, uint64_t word0, uint64_t word1 = 0, uint32_t n = 1) {
		words()[0] = word0;
		words()[1] = word1;
		const kaos_sysret c = call(child, tag, n);
		NEED(c.status == KAOS_OK, c.status);
		for (uint32_t h = 0; h < kaos_meta_recv_caps(c.r2); h++) {
			kaos_handle_t got = words()[kaos_meta_words(c.r2) - kaos_meta_recv_caps(c.r2) + h];
			service::close(got);
		}
		return c.r1;
	};
	NEED(as_child(KAOS_VFS_PROBE, 0, 0, 0) == KAOS_FS_DONE, 0);
	NEED(as_child(KAOS_VFS_NAMESPACE, 0) == KAOS_FS_NOT_ALLOWED, 0);
	NEED(as_child(KAOS_VFS_CONNECT, KAOS_VOLUME_DEV) == KAOS_FS_NOT_ALLOWED, 0);
	NEED(as_child(KAOS_VFS_CONNECT, KAOS_VOLUME_BOOTFS) == KAOS_FS_DONE, 0);
	NEED(as_child(KAOS_VFS_CONNECT, 9) == KAOS_FS_NOT_FOUND, 0);
	NEED(as_child(KAOS_VFS_UP, KAOS_VOLUME_BOOTFS) == KAOS_FS_NOT_ALLOWED, 0);
	NEED(as_child(KAOS_VFS_SESSION, KAOS_VFS_SYSTEM, 78, 2) == KAOS_FS_NOT_ALLOWED, 0);
	NEED(as_child(KAOS_VFS_MOUNT, 0) == KAOS_FS_NOT_ALLOWED, 0);
	service::close(child);

	// CROSS wants the covered directory itself: another one's export opens nothing.
	f = s.open("/", uint32_t{KAOS_FS_READ} | KAOS_FS_EXPORT);
	NEED(f, s.last);
	kaos_handle_t wrong = 0;
	NEED(s.ns.session(s.me, f.volume)->export_node(s.me, f.number, KAOS_FS_READ, wrong) == 0, 0);
	for (const uint64_t mount : {1, 2, 3}) {
		words()[0] = mount;
		words()[1] =
		    kcall(KAOS_SYS_CAP_COPY, wrong, uint32_t{KAOS_RIGHT_CALL} | KAOS_RIGHT_GRANT).r1;
		r = vfs(KAOS_VFS_CROSS, 2, 1);
		NEED(r.status == KAOS_OK && r.r1 != KAOS_FS_DONE, r.r1);
	}
	service::close(wrong);
	s.close(f);
}

// `vfs.dev`: a device is found by its name, and opened with what the fid may.
// `known`: the disk is the host test's, where sector n holds n, n + 1, ...
void vfs_disk(bool known)
{
	Space s;
	std::map<std::string, std::string> files;
	uint32_t dirs = 0;
	std::string disk;
	for (const uint64_t until = now() + 100 * kSecond; disk.empty(); pause_ms(50)) {
		NEED(now() < until, files.size()); // its driver starts
		files.clear();
		s.tree("/dev", files, dirs, false); // a device has no bytes of its own
		for (const auto& [path, bytes] : files) {
			if (path.rfind("/dev/disk/", 0) == 0 && path.ends_with("/raw")) {
				disk = path;
			}
		}
	}
	NEED(!known || disk == "/dev/disk/virtio_block/0/raw", disk.size());
	// What the drivers are trusted with: the disk's reaches memory with no table in the way.
	const fs::Fid list = s.open("/dev/system/trusted");
	NEED(list, s.last);
	const std::string trusted = s.read(list);
	NEED(trusted.starts_with("virtio_block /soc/") && trusted.find(" live ") != std::string::npos &&
	         trusted.back() == '\n',
	     trusted.size());
	kaos_node_info info{};
	fs::Fid f = s.open(disk, KAOS_FS_READ, 0, &info);
	NEED(f && (info.mode & KAOS_MODE_TYPE) == KAOS_MODE_DEVICE && info.volume == KAOS_VOLUME_DEV,
	     info.mode);
	uint32_t device_class = 0;
	kaos_handle_t driver = 0;
	// No more than the fid may: it was opened to read.
	NEED(s.ns.device(s.me, f, uint32_t{KAOS_ACCESS_READ} | KAOS_ACCESS_WRITE, device_class,
	                 driver) != 0 &&
	         driver == 0,
	     0);
	NEED(s.ns.device(s.me, f, 0, device_class, driver) != 0, 0);
	NEED(s.ns.device(s.me, f, KAOS_ACCESS_READ, device_class, driver) == 0 && driver != 0, 0);
	NEED(device_class == KAOS_DEVICE_BLOCK, device_class);
	{
		// From here the block protocol goes on without the vfs: sector n holds n, n + 1, ...
		devices::Disk d(driver);
		kaos_block_info blocks{};
		NEED(d.info(s.me, blocks) == KAOS_DEV_DONE && blocks.block_size == 512, 0);
		NEED(d.open(s.me) == KAOS_DEV_DONE, 0);
		NEED(d.submit({.tag = 5,
		               .op = KAOS_BLOCK_READ,
		               .flags = 0,
		               .blocks = 1,
		               .first = 3,
		               .offset = 0,
		               .reserved = {}}),
		     0);
		kaos_block_completion c{};
		while (!d.next(c)) {
			NEED(d.wait(now() + 100 * kSecond) == KAOS_DEV_DONE, 0);
		}
		NEED(c.status == KAOS_DEV_DONE, c.status);
		NEED(!known || (d.pool()[0] == std::byte{3} && d.pool()[9] == std::byte{12}), 0);
	}
	s.close(f);
	// A directory of /dev is no device, and neither is a file of another volume.
	f = s.open("/dev/disk");
	NEED(f && s.ns.device(s.me, f, KAOS_ACCESS_READ, device_class, driver) != 0, 0);
	s.close(f);
	f = s.open("/system/boot/services");
	NEED(f && s.ns.device(s.me, f, KAOS_ACCESS_READ, device_class, driver) != 0, 0);
	s.close(f);
}

// ---- Volumes on a disk: the test's disk has two that are called `one` ----

struct PartRecord {
	uint64_t next = 0, device = 0, number = 0, state = 0, volume = 0;
	std::string name;
};
std::vector<PartRecord> all_disks()
{
	std::vector<PartRecord> parts;
	for (uint64_t cursor = 0;;) {
		words()[0] = cursor;
		const kaos_sysret r = vfs(KAOS_VFS_DISKS, 1);
		NEED(r.status == KAOS_OK, r.status);
		if (r.r1 == KAOS_FS_NOT_FOUND) {
			return parts;
		}
		NEED(r.r1 == KAOS_FS_DONE && kaos_meta_words(r.r2) >= 11, r.r1);
		PartRecord p;
		p.next = words()[0];
		p.device = words()[1];
		p.number = uint32_t(words()[2]);
		p.state = words()[2] >> 32;
		p.volume = words()[9];
		p.name.assign(reinterpret_cast<const char*>(&words()[11]), words()[10]);
		parts.push_back(p);
		if (p.next == 0) {
			return parts;
		}
		cursor = p.next;
	}
}
std::set<std::string> top(Space& s)
{
	const fs::Fid root = s.open("/");
	NEED(root, s.last);
	std::set<std::string> names;
	for (const auto& [name, type] : s.list(root)) {
		names.insert(name);
	}
	s.close(root);
	return names;
}
// Until `/` holds exactly these besides `dev` and `system`.
void wait_top(Space& s, std::set<std::string> want)
{
	want.insert("dev");
	want.insert("system");
	for (const uint64_t until = now() + 100 * kSecond; top(s) != want; pause_ms(20)) {
		NEED(now() < until, top(s).size());
	}
}
uint64_t volume_of(Space& s, const std::string& path)
{
	kaos_node_info info{};
	const fs::Fid f = s.open(path, KAOS_FS_READ, 0, &info);
	NEED(f, uint64_t(uint32_t(s.last)));
	s.close(f);
	return info.volume;
}
std::string text_of(Space& s, const std::string& path)
{
	const fs::Fid f = s.open(path);
	NEED(f, uint64_t(uint32_t(s.last)));
	std::string text = s.read(f);
	s.close(f);
	return text;
}

// The next notice, which is to be there in ten seconds.
fs::Notice notice_of(fs::NoticePort& port)
{
	fs::Notice n;
	for (const uint64_t until = now() + 10 * kSecond;;) {
		const fs::NoticeReader::Got got = port.next(n);
		NEED(got != fs::NoticeReader::Broken, 0);
		if (got == fs::NoticeReader::One) {
			return n;
		}
		const fs::status_t waited = port.wait(until);
		NEED(waited == 0, uint64_t(uint32_t(waited)));
	}
}
bool no_notice(fs::NoticePort& port, uint64_t ms)
{
	fs::Notice n;
	return port.wait(now() + ms * 1'000'000) != 0 && port.next(n) == fs::NoticeReader::None;
}

// `fs.cross`.
void vfs_mount()
{
	Space s;
	wait_top(s, {"one", "one 1"});
	// Down into each, and what a walk inside finds.
	NEED(text_of(s, "/one/hello") == "hello from one", 0);
	NEED(text_of(s, "/one 1/hello") == "hello from one", 0);
	NEED(text_of(s, "/one/dir/deep/file") == "deep", 0);
	NEED(text_of(s, "/one/dir/up") == "hello from one", 0); // a link inside the volume
	const uint64_t first = volume_of(s, "/one/hello"), second = volume_of(s, "/one 1/hello");
	NEED(first >= KAOS_VOLUME_FIRST_DISK && second >= KAOS_VOLUME_FIRST_DISK && first != second,
	     first);
	// Up again, over the volume's root, and into the other.
	NEED(volume_of(s, "/one/..") == KAOS_VOLUME_ROOT, 0);
	NEED(volume_of(s, "/one/dir/deep/../../..") == KAOS_VOLUME_ROOT, 0);
	NEED(volume_of(s, "/one/dir/../../one 1/dir") == second, 0);
	NEED(text_of(s, "/one/../system/../one 1/../one/hello") == "hello from one", 0);
	NEED(!s.open("/one/nothing"), 0);

	// The partitions as the vfs tells them.
	std::vector<PartRecord> parts = all_disks();
	NEED(parts.size() == 3, parts.size());
	NEED(parts[0].number == 1 && parts[1].number == 2 && parts[2].number == 3, 0);
	NEED(parts[0].state == KAOS_VFS_PART_MOUNTED && parts[1].state == KAOS_VFS_PART_MOUNTED &&
	         parts[2].state == KAOS_VFS_PART_UNKNOWN,
	     parts[2].state);
	NEED(parts[0].name == "one" && parts[2].name == "other" && parts[2].volume == 0, 0);
	NEED(
	    (std::set<uint64_t>{parts[0].volume, parts[1].volume} == std::set<uint64_t>{first, second}),
	    0);
	// And the volumes.
	std::vector<uint64_t> volumes;
	for (uint64_t cursor = 0;;) {
		words()[0] = cursor;
		const kaos_sysret r = vfs(KAOS_VFS_VOLUMES, 1);
		NEED(r.status == KAOS_OK && r.r1 == KAOS_FS_DONE, r.r1);
		kaos_fs_info info{};
		std::memcpy(&info, &words()[3], sizeof info);
		volumes.push_back(info.volume);
		NEED(info.volume < KAOS_VOLUME_FIRST_DISK || std::string(info.volume_name) == "one",
		     info.volume);
		cursor = words()[0];
		if (cursor == 0) {
			break;
		}
	}
	NEED((volumes ==
	      std::vector<uint64_t>{1, 2, 3, std::min(first, second), std::max(first, second)}),
	     volumes.size());

	// Who watches the volumes hears of what follows (LLD-06.6): the ring first.
	words()[0] = 77;
	const kaos_sysret early = vfs(KAOS_VFS_WATCH_MOUNTS, 1);
	NEED(early.status == KAOS_OK && early.r1 == KAOS_FS_BAD_REQUEST, early.r1);
	const fs::status_t watched = s.ns.watch_mounts(s.me, 77);
	NEED(watched == 0, uint64_t(uint32_t(watched)));
	fs::NoticePort& port = s.ns.mount_notices();
	NEED(no_notice(port, 20), 0);

	// Unmount under use: not without "even if". With it the volume goes, and only that one.
	const PartRecord gone = parts[0].volume == first ? parts[0] : parts[1];
	const fs::Fid held = s.open("/one/hello");
	NEED(held, 0);
	words()[0] = first;
	words()[1] = 0;
	kaos_sysret r = vfs(KAOS_VFS_UNMOUNT, 2);
	NEED(r.status == KAOS_OK && r.r1 == KAOS_FS_BUSY, r.r1);
	// And who has it: this service, whom the vfs knows by the badge of init's.
	NEED((words()[0] & KAOS_BADGE_INIT) != 0 && words()[1] == 0 && words()[2] == 0, words()[0]);
	NEED(s.read(held) == "hello from one", 0);
	words()[0] = KAOS_VOLUME_BOOTFS; // one of the vfs's own cannot be
	words()[1] = 1;
	r = vfs(KAOS_VFS_UNMOUNT, 2);
	NEED(r.status == KAOS_OK && r.r1 == KAOS_FS_NOT_ALLOWED, r.r1);
	words()[0] = first;
	words()[1] = 1;
	r = vfs(KAOS_VFS_UNMOUNT, 2);
	NEED(r.status == KAOS_OK && r.r1 == KAOS_FS_DONE, r.r1);
	wait_top(s, {"one 1"});
	fs::Notice told = notice_of(port);
	NEED(told.head.opcode == KAOS_FS_NOTE_UNMOUNTED && told.head.kind == KAOS_FS_NOTE_VOLUMES &&
	         told.head.cookie == 77 && told.head.to == first && told.head.fields == 0 &&
	         told.head.volume == KAOS_VOLUME_ROOT && told.text() == "one",
	     told.head.opcode);
	NEED(!s.open("/one/hello"), 0);
	std::vector<std::byte> piece(16);
	size_t done = 0;
	NEED(s.ns.session(s.me, held.volume)->read(s.me, held.number, 0, piece, done) != 0, 0);
	NEED(text_of(s, "/one 1/dir/deep/file") == "deep", 0);
	parts = all_disks();
	NEED(parts.size() == 3, 0);
	for (const PartRecord& p : parts) {
		NEED(p.number != gone.number || (p.state == KAOS_VFS_PART_KNOWN && p.volume == 0), p.state);
	}

	// Mounted again it is a new volume, with the name that is free again.
	words()[0] = gone.device | gone.number << 32;
	r = vfs(KAOS_VFS_MOUNT, 1);
	NEED(r.status == KAOS_OK && r.r1 == KAOS_FS_DONE, r.r1);
	const uint64_t third = words()[0];
	NEED(third > first && third > second, third);
	wait_top(s, {"one", "one 1"});
	told = notice_of(port);
	NEED(told.head.opcode == KAOS_FS_NOTE_MOUNTED && told.head.kind == KAOS_FS_NOTE_VOLUMES &&
	         told.head.cookie == 77 && told.head.to == third && told.text() == "one" &&
	         told.head.directory != 0,
	     told.head.opcode);
	NEED(no_notice(port, 20), 0);
	NEED(volume_of(s, "/one/hello") == third, 0);
	NEED(text_of(s, "/one/hello") == "hello from one", 0);
	words()[0] = gone.device | gone.number << 32; // twice is refused
	r = vfs(KAOS_VFS_MOUNT, 1);
	NEED(r.status == KAOS_OK && r.r1 == KAOS_FS_BUSY, r.r1);
	words()[0] = gone.device | uint64_t{3} << 32; // and so is what no file system knows
	r = vfs(KAOS_VFS_MOUNT, 1);
	NEED(r.status == KAOS_OK && r.r1 == KAOS_FS_UNSUPPORTED, r.r1);
	words()[0] = gone.device | uint64_t{9} << 32;
	r = vfs(KAOS_VFS_MOUNT, 1);
	NEED(r.status == KAOS_OK && r.r1 == KAOS_FS_NOT_FOUND, r.r1);
}

// For the test of the system's end: both volumes are there, and in use.
void vfs_mounted()
{
	Space s;
	wait_top(s, {"one", "one 1"});
	NEED(s.open("/one/hello") && s.open("/one 1/hello"), 0);
}

// A call until it is done: while the server is away it answers that it is busy.
template <class F> void until_done(F f)
{
	for (const uint64_t until = now() + 100 * kSecond;; pause_ms(20)) {
		if (f()) {
			return;
		}
		NEED(now() < until, 0);
	}
}

// §4.12: the server ends, and is started again.
void vfs_ends()
{
	Space s;
	wait_top(s, {"one", "one 1"});
	const uint64_t volume = volume_of(s, "/one/hello");
	const fs::Fid kept = s.open("/one/hello");
	NEED(kept, 0);
	Session& session = *s.ns.session(s.me, kept.volume);
	const auto reads = [&] {
		std::vector<std::byte> piece(64);
		size_t done = 0;
		return session.read(s.me, kept.number, 0, piece, done) == 0 && done == 14;
	};
	for (uint32_t round = 0; round < 2; round++) {
		NEED(!s.open("/one/die!"), round); // its server ends with this
		// The fid of before goes on with the new server, and so does the path.
		until_done(reads);
		until_done([&] { return bool(s.open("/one/dir/deep/file")); });
		NEED(volume_of(s, "/one/hello") == volume, round);
		NEED(top(s).contains("one"), round);
	}
	// The third end in a minute: the volume is given up, and the other is not touched.
	NEED(!s.open("/one/die!"), 3);
	wait_top(s, {"one 1"});
	NEED(!reads(), 0);
	NEED(!s.open("/one/hello"), 0);
	NEED(text_of(s, "/one 1/hello") == "hello from one", 0);
	uint32_t given_up = 0;
	for (const PartRecord& p : all_disks()) {
		given_up += p.state == KAOS_VFS_PART_GIVEN_UP ? 1 : 0;
	}
	NEED(given_up == 1, given_up);
}

// `vfs.hang`.
struct Beside {
	Session* session = nullptr;
	uint32_t fid = 0;
	uint32_t reads = 0, failures = 0;
	bool over = false;
};
void beside(uint64_t arg)
{
	auto& b = *reinterpret_cast<Beside*>(arg);
	const Caller me = service::me();
	while (!__atomic_load_n(&b.over, __ATOMIC_ACQUIRE)) {
		std::vector<std::byte> piece(64);
		size_t done = 0;
		const bool good = b.session->read(me, b.fid, 0, piece, done) == 0 && done == 14;
		(void)__atomic_fetch_add(good ? &b.reads : &b.failures, 1, __ATOMIC_RELEASE);
		pause_ms(500);
	}
	for (;;) {
		pause_ms(1'000'000);
	}
}
void vfs_hang()
{
	Space s;
	wait_top(s, {"one", "one 1"});
	const uint64_t volume = volume_of(s, "/one/hello");
	const fs::Fid other = s.open("/one 1/hello");
	NEED(other, 0);
	static Beside b;
	b.session = s.ns.session(s.me, other.volume);
	b.fid = other.number;
	NEED(service::spawn(beside, reinterpret_cast<uint64_t>(&b), 20, "beside"), 0);

	const uint64_t start = now();
	NEED(!s.open("/one/hang!"), 0); // it comes back when the vfs has ended the server
	until_done([&] { return bool(s.open("/one/hello")); });
	const uint64_t took = now() - start;
	// Three times kProbeTime, not at the first miss; and at most one more, which is the rest
	// until the next question.
	NEED(took < 45 * kSecond, took);
	NEED(took > 20 * kSecond, took);
	NEED(volume_of(s, "/one/hello") == volume, 0);
	__atomic_store_n(&b.over, true, __ATOMIC_RELEASE);
	NEED(__atomic_load_n(&b.failures, __ATOMIC_ACQUIRE) == 0, b.failures);
	NEED(__atomic_load_n(&b.reads, __ATOMIC_ACQUIRE) > 20, b.reads);
}

// ---- The loader and volumes (LLD-03.3) ----

struct LoadCall { // a thread of its own: this one waits for a volume that hangs
	kaos_handle_t file = 0;
	uint64_t volume = 0;
	uint32_t error = 0, done = 0;
};
void load_beside(uint64_t at)
{
	LoadCall& c = *reinterpret_cast<LoadCall*>(at);
	loader::Image image;
	loader::ErrorDetail detail;
	c.error = loader::load(self().startup.slot(KAOS_SLOT_LOADER), service::me(), c.volume, c.file,
	                       0, image, detail);
	__atomic_store_n(&c.done, 1U, __ATOMIC_RELEASE);
	for (;;) {
		pause_ms(100'000);
	}
}

struct Loads {
	Space& s;
	kaos_handle_t loader = self().startup.slot(KAOS_SLOT_LOADER);
	uint64_t detail = 0;

	kaos_handle_t exported(const std::string& path, uint32_t& volume,
	                       uint32_t rights = uint32_t{KAOS_FS_READ} | KAOS_FS_EXECUTE) const
	{
		const fs::Fid f = s.open(path, rights | KAOS_FS_EXPORT);
		NEED(f, uint64_t(uint32_t(s.last)));
		kaos_handle_t h = 0;
		const fs::status_t r = s.ns.session(s.me, f.volume)->export_node(s.me, f.number, rights, h);
		NEED(r == 0 && h != 0, uint64_t(uint32_t(r)));
		volume = f.volume;
		s.close(f);
		return h;
	}
	uint32_t load(const std::string& path, loader::Image& image, uint32_t flags = 0,
	              uint32_t rights = uint32_t{KAOS_FS_READ} | KAOS_FS_EXECUTE)
	{
		uint32_t volume = 0;
		kaos_handle_t h = exported(path, volume, rights);
		loader::ErrorDetail d;
		const uint32_t e = loader::load(loader, s.me, volume, h, flags, image, d);
		detail = d.word[0];
		service::close(h);
		return e;
	}
	void write(const std::string& path, const std::string& data, uint64_t at = 0) const
	{
		const fs::Fid f = s.open(path, kReadWrite, KAOS_FS_WALK_CREATE);
		NEED(f, uint64_t(uint32_t(s.last)));
		size_t done = 0;
		Session& session = *s.ns.session(s.me, f.volume);
		if (at == 0) {
			write_all(session, f.number, data);
		} else {
			NEED(session.write(s.me, f.number, at, bytes(data), done) == 0 && done == data.size(),
			     done);
		}
		s.close(f);
	}
};

// Two volumes, of which one hangs: `loader.hang`. The other's loads, and the boot image's, do not
// wait for it.
void loader_hang()
{
	Space s;
	wait_top(s, {"one", "one 1"});
	Loads l{.s = s};
	const fs::Fid self_file = s.open(self().startup.exe_path());
	const std::string program = s.read(self_file);
	s.close(self_file);
	l.write("/one/program", program);
	l.write("/one 1/program", program);
	// All that needs the namespace is done before: who sends the order holds it until the vfs has
	// ended the server.
	static LoadCall held;
	uint32_t volume = 0, other = 0, boot = 0;
	held.file = l.exported("/one/program", volume);
	held.volume = volume;
	const kaos_handle_t there = l.exported("/one 1/program", other),
	                    here = l.exported(self().startup.exe_path(), boot);
	loader::Image image;
	loader::ErrorDetail detail;
	uint32_t e = l.load("/one/hello", image); // so that the loader has a session there
	NEED(e == KAOS_LOADER_NOT_AN_IMAGE, e);
	NEED(service::spawn(
	         [](uint64_t) {
		         Space of_mine;
		         (void)of_mine.open("/one/hang!");
		         for (;;) {
			         pause_ms(100'000);
		         }
	         },
	         0, 20, "hang"),
	     0);
	pause_ms(200);
	NEED(service::spawn(load_beside, reinterpret_cast<uint64_t>(&held), 20, "load"), 0);
	pause_ms(200);
	NEED(__atomic_load_n(&held.done, __ATOMIC_ACQUIRE) == 0, held.error);
	const uint64_t start = now();
	e = loader::load(l.loader, s.me, other, there, 0, image, detail);
	NEED(e == 0, e);
	e = loader::load(l.loader, s.me, boot, here, 0, image, detail);
	NEED(e == 0, e);
	NEED(now() - start < 2 * kSecond, now() - start);
	NEED(__atomic_load_n(&held.done, __ATOMIC_ACQUIRE) == 0, held.error);
	until_done([&] { return __atomic_load_n(&held.done, __ATOMIC_ACQUIRE) != 0; });
	NEED(held.error == KAOS_LOADER_IO, held.error); // after kIoDeadline
}

void vfs_dev()
{
	vfs_disk(true);
}
void vfs_any_disk()
{
	vfs_disk(false);
}

} // namespace

// ---- KFS's own server under the vfs (h3_kfs): the volume `work`, which the test made ----

std::string kfs_pattern(size_t n, uint64_t seed)
{
	std::string text(n, '\0');
	for (size_t i = 0; i < n; i++) {
		text[i] = char('a' + (i * 7 + seed * 11 + i / 4096) % 26);
	}
	return text;
}

// A part of a file's memory in this program (LLD-06.8 §4.7).
struct Mapping {
	volatile uint8_t* at = nullptr;
	uint64_t first = 0, bytes = 0, pages = 0;
	kaos_handle_t memory = 0;
};
// `pages` from `page` of the memory that has `offset`; all of it with 0.
Mapping map_of(Space& s, fs::Fid f, uint32_t rights, uint64_t offset, uint64_t page = 0,
               uint64_t pages = 0)
{
	Mapping m;
	const fs::status_t r = s.ns.session(s.me, f.volume)
	                           ->map(s.me, f.number, rights, offset, m.first, m.bytes, m.memory);
	NEED(r == 0 && m.memory != 0, uint64_t(uint32_t(r)));
	m.pages = pages != 0 ? pages : m.bytes / 4096;
	const uint32_t prot =
	    uint32_t{KAOS_PROT_READ} | ((rights & KAOS_FS_WRITE) != 0 ? uint32_t{KAOS_PROT_WRITE} : 0U);
	m.at = reinterpret_cast<volatile uint8_t*>(kcall(KAOS_SYS_VM_MAP,
	                                                 self().startup.slot(KAOS_SLOT_DOMAIN),
	                                                 m.memory, page, m.pages, 0, prot)
	                                               .r1);
	NEED(m.at != nullptr, offset);
	return m;
}
void unmap(Mapping& m)
{
	NEED(kcall(KAOS_SYS_VM_UNMAP, self().startup.slot(KAOS_SLOT_DOMAIN),
	           reinterpret_cast<uint64_t>(m.at), m.pages)
	             .status == KAOS_OK,
	     0);
	service::close(m.memory);
	m.at = nullptr;
}
bool same(const Mapping& m, const std::string& text, size_t at, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (m.at[i] != uint8_t(text[at + i])) {
			return false;
		}
	}
	return true;
}
uint32_t flags_of(Space& s, const std::string& path, uint64_t* version = nullptr)
{
	kaos_node_info info{};
	const fs::Fid f = s.open(path, KAOS_FS_READ, 0, &info);
	NEED(f, uint64_t(uint32_t(s.last)));
	s.close(f);
	if (version != nullptr) {
		*version = info.data_version;
	}
	return info.flags;
}

constexpr uint64_t kMiB = 1 << 20;

// Mounting, files, and `cache.same` (LLD-06.8 §8): read() and a mapping see one content, in
// both directions, over the borders of the segments; `cache.unmapped`: UNSTABLE ends after the
// last unmap, also when the fid was closed before.
// LLD-06.5 with the real server: an index, a query whose answer comes in pieces by the reply
// and by the area, a token, and a text that is wrong.
void kfs_query()
{
	constexpr uint32_t kAllRights = KAOS_FS_RIGHTS & ~uint32_t{KAOS_FS_APPEND_ONLY};
	constexpr uint32_t kTypeInt32 = 0x4C4F4E47;
	Space s;
	wait_top(s, {"work"});
	const fs::Fid top = s.open("/work", kAllRights);
	NEED(top, uint64_t(uint32_t(s.last)));
	Session& session = *s.ns.session(s.me, top.volume);
	fs::status_t st = session.index_create(s.me, top.number, "rank", kTypeInt32);
	NEED(st == 0, uint64_t(uint32_t(st)));
	// The scrub goes on beside all that follows (LLD-06.4 §4.11); its end is waited for below.
	kaos_fs_tend scrub{};
	kaos_fs_bad bad[KAOS_FS_BAD_MAX]{};
	size_t bads = 0;
	st = session.tend(s.me, KAOS_FS_TEND_SCRUB, top.number, 0, bad, bads, scrub);
	NEED(st == 0 && scrub.running == 1, uint64_t(uint32_t(st)));
	const fs::Fid dir =
	    s.open("/work/asked", kAllRights, KAOS_FS_WALK_CREATE | KAOS_FS_WALK_MAKE_DIR);
	NEED(dir, uint64_t(uint32_t(s.last)));
	constexpr uint32_t kFiles = 600;
	for (uint32_t i = 0; i < kFiles; i++) {
		const std::string path = "/work/asked/item" + std::to_string(i);
		const fs::Fid f = s.open(path, kReadWrite | KAOS_FS_WRITE_ATTR, KAOS_FS_WALK_CREATE);
		NEED(f, i);
		const int32_t rank = int32_t(i % 10);
		st = session.attr_write(s.me, f.number, "rank", kTypeInt32, 0,
		                        {reinterpret_cast<const std::byte*>(&rank), sizeof rank}, true);
		NEED(st == 0, uint64_t(uint32_t(st)));
		write_all(session, f.number, path);
		s.close(f);
	}
	// The index is there, and built from nothing: ready at once or soon.
	for (const uint64_t until = now() + 100 * kSecond;; pause_ms(50)) {
		bool ready = false;
		uint64_t next = 0;
		for (uint64_t cookie = 0;; cookie = next) {
			fs::IndexInfo info;
			st = session.index_list(s.me, cookie, next, info);
			NEED(st == 0, uint64_t(uint32_t(st)));
			if (next == 0) {
				break;
			}
			ready = ready || (std::string_view(info.name, info.name_size) == "rank" &&
			                  info.state == 0 && info.entries == kFiles);
		}
		if (ready) {
			break;
		}
		NEED(now() < until, 0);
	}
	struct Hit {
		uint64_t ino = 0, token = 0;
		std::string name;
	};
	const auto ask = [&](std::string_view text, uint32_t flags, size_t room, bool& scan) {
		fs::Query q;
		const fs::status_t asked = session.query(s.me, dir.number, text, flags, 0, q);
		NEED(asked == 0, uint64_t(uint32_t(asked)));
		scan = q.scan;
		std::vector<Hit> hits;
		std::vector<std::byte> piece(room);
		for (bool end = false; !end;) {
			size_t done = 0;
			const fs::status_t got = session.query_next(s.me, q.number, piece, done, end);
			NEED(got == 0, uint64_t(uint32_t(got)));
			for (size_t at = 0; at < done;) {
				kaos_fs_dirent d{};
				__builtin_memcpy(&d, piece.data() + at, sizeof d);
				NEED(d.size >= sizeof d + 16 && at + d.size <= done, at);
				Hit h;
				h.ino = d.ino;
				h.name.assign(reinterpret_cast<const char*>(piece.data()) + at + sizeof d,
				              d.name_length);
				__builtin_memcpy(&h.token, piece.data() + at + d.size - 8, 8);
				hits.push_back(h);
				at += d.size;
			}
		}
		NEED(session.query_close(s.me, q.number) == 0, 0);
		return hits;
	};
	bool scan = false;
	// 60 files have the rank; the pieces come by the reply alone, and by the area.
	for (const size_t room : {size_t{304}, size_t{4096}, size_t{32768}}) {
		const std::vector<Hit> hits = ask("rank == 3 && name == \"item*\"", 0, room, scan);
		NEED(hits.size() == kFiles / 10 && !scan, hits.size());
		for (const Hit& h : hits) {
			NEED(h.name.starts_with("item") && h.name.ends_with('3'), 0);
		}
	}
	const std::vector<Hit> scanned =
	    ask("rank == 3 || BEOS:TYPE == \"none\"", KAOS_FS_QUERY_SCAN, 4096, scan);
	NEED(scanned.size() == kFiles / 10 && scan, scanned.size());
	// A token opens what the query returned.
	fs::Query q;
	NEED(session.query(s.me, dir.number, "name == item77", 0, 0, q) == 0 && !q.scan, 0);
	std::vector<std::byte> piece(512);
	size_t done = 0;
	bool end = false;
	NEED(session.query_next(s.me, q.number, piece, done, end) == 0 && done >= 56, done);
	kaos_fs_dirent d{};
	uint64_t token = 0;
	__builtin_memcpy(&d, piece.data(), sizeof d);
	__builtin_memcpy(&token, piece.data() + d.size - 8, 8);
	const uint32_t number = KAOS_FS_FIDS_PER_SESSION - 1;
	kaos_node_info info{};
	NEED(session.redeem_token(s.me, q.number, d.ino, token ^ 2, number, KAOS_FS_READ, &info) != 0,
	     0);
	st = session.redeem_token(s.me, q.number, d.ino, token, number, KAOS_FS_READ, &info);
	NEED(st == 0 && info.ino == d.ino, uint64_t(uint32_t(st)));
	NEED(read_all(session, number) == "/work/asked/item77", 0);
	NEED(session.close(s.me, number) == 0, 0);
	NEED(session.query_close(s.me, q.number) == 0, 0);
	// A text that is wrong: what, and where.
	st = session.query(s.me, dir.number, "name == a || (size > 3", 0, 0, q);
	NEED(st == fsserver::kBadValue && q.fault == 5 && q.place == 22, q.place);
	st = session.query(s.me, dir.number, "colour == red", 0, 0, q);
	NEED(st == fsserver::kBadValue && q.fault == 9, q.fault);
	st = session.tend(s.me, KAOS_FS_TEND_SCRUB, dir.number + 1000, 0, bad, bads, scrub);
	NEED(st != 0, 0); // no such fid
	// A whole pass while somebody asks all the time: there is time between two questions.
	st = session.tend(s.me, KAOS_FS_TEND_SCRUB, top.number, 0, bad, bads, scrub);
	NEED(st == 0, uint64_t(uint32_t(st)));
	for (const uint64_t until = now() + 60 * kSecond;; pause_ms(1)) {
		st = session.tend(s.me, KAOS_FS_TEND_STATE, top.number, 0, bad, bads, scrub);
		NEED(st == 0, uint64_t(uint32_t(st)));
		if (scrub.running == 0) {
			break;
		}
		NEED(now() < until, scrub.nodes);
	}
	NEED(scrub.nodes != 0 && scrub.healed == 0 && scrub.lost == 0 && scrub.bad == 0 && bads == 0,
	     scrub.nodes);
	s.close(dir);
	s.close(top);
}

// LLD-06.6 with the real server: the ring of a session, watches of a directory and of a file,
// the timer for a file that is written, and a live query's updates with their tokens.
void kfs_notices()
{
	constexpr uint32_t kAllRights = KAOS_FS_RIGHTS & ~uint32_t{KAOS_FS_APPEND_ONLY};
	Space s;
	wait_top(s, {"work"});
	const fs::Fid dir =
	    s.open("/work/seen", kAllRights, KAOS_FS_WALK_CREATE | KAOS_FS_WALK_MAKE_DIR);
	NEED(dir, uint64_t(uint32_t(s.last)));
	Session& session = *s.ns.session(s.me, dir.volume);
	const auto ino = [&](fs::Fid of) {
		kaos_node_info info{};
		NEED(session.stat(s.me, of.number, info) == 0, of.number);
		return uint64_t{info.ino};
	};
	const uint64_t dir_ino = ino(dir);
	// A watch needs the ring.
	NEED(session.watch(s.me, dir.number, KAOS_FS_WATCH_DIRECTORY, 5) != 0, 0);
	fs::status_t st = session.open_notices(s.me);
	NEED(st == 0, uint64_t(uint32_t(st)));
	st = session.watch(s.me, dir.number, KAOS_FS_WATCH_DIRECTORY, 5);
	NEED(st == 0, uint64_t(uint32_t(st)));
	NEED(no_notice(session.notices(), 50), 0);

	const fs::Fid f = s.open("/work/seen/first", kAllRights, KAOS_FS_WALK_CREATE);
	NEED(f, uint64_t(uint32_t(s.last)));
	fs::Notice n = notice_of(session.notices());
	NEED(n.head.opcode == KAOS_FS_NOTE_CREATED && n.head.cookie == 5 && n.text() == "first" &&
	         n.head.ino == ino(f) && n.head.directory == dir_ino && n.head.volume == f.volume,
	     n.head.opcode);
	NEED(session.rename(s.me, dir.number, "first", dir.number, "second", 0) == 0, 0);
	n = notice_of(session.notices());
	NEED(n.head.opcode == KAOS_FS_NOTE_MOVED && n.text() == "second" && n.head.to == dir_ino &&
	         n.head.directory == dir_ino,
	     n.head.opcode);

	// A file that is written: one notice at once, and the last one by the server's timer.
	st = session.watch(s.me, f.number, KAOS_FS_WATCH_STAT | KAOS_FS_WATCH_INTERIM_STAT, 6);
	NEED(st == 0, uint64_t(uint32_t(st)));
	size_t done = 0;
	for (int i = 0; i < 20; i++) {
		NEED(session.write(s.me, f.number, uint64_t(i) * 4, bytes(std::string("data")), done) == 0,
		     i);
	}
	n = notice_of(session.notices());
	NEED(n.head.opcode == KAOS_FS_NOTE_STAT && n.head.cookie == 6 && n.head.ino == ino(f) &&
	         (n.head.fields & KAOS_FS_STAT_SIZE) != 0 &&
	         (n.head.fields & KAOS_FS_STAT_INTERIM_UPDATE) != 0,
	     n.head.fields);
	n = notice_of(session.notices()); // nothing asks the server: it comes when its time has come
	NEED(n.head.opcode == KAOS_FS_NOTE_STAT && n.head.cookie == 6, n.head.opcode);
	NEED(no_notice(session.notices(), 300), 0);
	uint64_t ended = 0;
	NEED(session.unwatch(s.me, 6, 0, ended) == 0 && ended == 1, ended);

	// A live query: what begins to match is told, with a token that opens it.
	fs::Query q;
	st = session.query(s.me, dir.number, "name == \"n*\"", KAOS_FS_QUERY_LIVE, 9, q);
	NEED(st == 0 && !q.scan, uint64_t(uint32_t(st)));
	std::vector<std::byte> piece(4096);
	bool end = false;
	NEED(session.query_next(s.me, q.number, piece, done, end) == 0 && done == 0 && end, done);
	const fs::Fid named = s.open("/work/seen/named", kReadWrite, KAOS_FS_WALK_CREATE);
	NEED(named, uint64_t(uint32_t(s.last)));
	write_all(session, named.number, "by its token");
	bool by_watch = false, by_query = false;
	uint64_t token = 0;
	for (int i = 0; i < 2; i++) {
		n = notice_of(session.notices());
		NEED(n.head.opcode == KAOS_FS_NOTE_CREATED && n.text() == "named", n.head.opcode);
		by_watch = by_watch || (n.head.kind == KAOS_FS_NOTE_MONITOR && n.head.cookie == 5);
		if (n.head.kind == KAOS_FS_NOTE_QUERY && n.head.cookie == 9) {
			by_query = true;
			token = n.head.to;
		}
	}
	NEED(by_watch && by_query, 0);
	const uint32_t number = KAOS_FS_FIDS_PER_SESSION - 2;
	st = session.redeem_token(s.me, q.number, ino(named), token, number, KAOS_FS_READ, nullptr);
	NEED(st == 0, uint64_t(uint32_t(st)));
	NEED(read_all(session, number) == "by its token", 0);
	NEED(session.close(s.me, number) == 0, 0);
	NEED(session.rename(s.me, dir.number, "named", dir.number, "other", 0) == 0, 0);
	bool moved = false, left = false;
	for (int i = 0; i < 2; i++) {
		n = notice_of(session.notices());
		moved = moved || (n.head.opcode == KAOS_FS_NOTE_MOVED && n.head.cookie == 5);
		left = left || (n.head.opcode == KAOS_FS_NOTE_REMOVED && n.head.cookie == 9 &&
		                n.head.kind == KAOS_FS_NOTE_QUERY && n.text() == "named");
	}
	NEED(moved && left, 0);
	NEED(session.query_close(s.me, q.number) == 0, 0);

	// A reader that does not read: the ring fills once, and says so when it is read again.
	for (int i = 0; i < 1500; i++) {
		const fs::Fid each =
		    s.open("/work/seen/many" + std::to_string(i), kReadWrite, KAOS_FS_WALK_CREATE);
		NEED(each, uint64_t(i));
		s.close(each);
	}
	uint32_t told = 0;
	bool overflow = false;
	while (!overflow) {
		n = notice_of(session.notices());
		overflow = n.head.opcode == KAOS_FS_NOTE_OVERFLOW;
		told += overflow ? 0 : 1;
		NEED(overflow || n.head.opcode == KAOS_FS_NOTE_CREATED, n.head.opcode);
	}
	NEED(told > 900 && told < 1500, told);
	const fs::Fid after = s.open("/work/seen/after", kReadWrite, KAOS_FS_WALK_CREATE);
	NEED(after, 0);
	n = notice_of(session.notices());
	NEED(n.head.opcode == KAOS_FS_NOTE_CREATED && n.text() == "after", n.head.opcode);
}

// `notice.restart`: the server is killed. The reader hears that it has gone, makes its ring and
// its watches again, and is told as before.
void kfs_notices_restart()
{
	constexpr uint32_t kAllRights = KAOS_FS_RIGHTS & ~uint32_t{KAOS_FS_APPEND_ONLY};
	Space s;
	wait_top(s, {"work"});
	const fs::Fid dir =
	    s.open("/work/again", kAllRights, KAOS_FS_WALK_CREATE | KAOS_FS_WALK_MAKE_DIR);
	NEED(dir, uint64_t(uint32_t(s.last)));
	Session& session = *s.ns.session(s.me, dir.volume);
	const auto ino = [&](fs::Fid of) {
		kaos_node_info info{};
		NEED(session.stat(s.me, of.number, info) == 0, of.number);
		return uint64_t{info.ino};
	};
	NEED(session.open_notices(s.me) == 0, 0);
	NEED(session.watch(s.me, dir.number, KAOS_FS_WATCH_DIRECTORY, 1) == 0, 0);
	for (uint32_t round = 0; round < 2; round++) {
		const std::string name = "/work/again/f" + std::to_string(round);
		const fs::Fid f = s.open(name, kReadWrite, KAOS_FS_WALK_CREATE);
		NEED(f, round);
		const fs::Notice n = notice_of(session.notices());
		NEED(n.head.opcode == KAOS_FS_NOTE_CREATED && n.head.ino == ino(f), round);
		// The requests' rings went with the first server too: they are opened again here.
		until_done([&] { return session.sync(s.me, f.number, false) == 0; });
		NEED(!s.open("/work/die!"), round);
		// The ringer went with the server.
		const fs::status_t waited = session.notices().wait(now() + 20 * kSecond);
		NEED(waited == fsserver::kBusy, uint64_t(uint32_t(waited)));
		until_done([&] { return session.open_notices(s.me) == 0; });
		// A watch before the ring is anew would be refused; now it is the same as before.
		until_done(
		    [&] { return session.watch(s.me, dir.number, KAOS_FS_WATCH_DIRECTORY, 1) == 0; });
	}
	const fs::Fid last = s.open("/work/again/last", kReadWrite, KAOS_FS_WALK_CREATE);
	NEED(last, 0);
	const fs::Notice n = notice_of(session.notices());
	NEED(n.head.opcode == KAOS_FS_NOTE_CREATED && n.text() == "last", n.head.opcode);
}

// Images from a volume (LLD-03.3 §8): `loader.write-then-load`, `loader.fake-fs`,
// `loader.exe-user`, both keys, and a program that is started from a file of the volume.
void kfs_loader()
{
	Space s;
	wait_top(s, {"work"});
	Loads l{.s = s};
	const std::string path = self().startup.exe_path();
	const fs::Fid self_file = s.open(path);
	const std::string program = s.read(self_file);
	s.close(self_file);
	l.write("/work/program", program);
	l.write("/work/copy", program);

	loader::Image a, b, boot;
	uint32_t e = l.load("/work/program", a, KAOS_LOAD_DIGEST);
	NEED(e == 0, uint64_t{e} << 32 | uint32_t(l.detail));
	loader::ErrorDetail detail;
	NEED(loader::load_boot(l.loader, s.me, path.c_str() + 1, KAOS_LOAD_DIGEST, boot, detail) == 0,
	     detail.word[0]);
	NEED(a.id > UINT32_MAX && a.entry == boot.entry && a.segment_count == boot.segment_count, a.id);
	NEED(std::memcmp(a.digest, boot.digest, sizeof a.digest) == 0, 0);
	// Its resources: read, from the loader's memory, and with another file's name.
	const uint32_t both = uint32_t{KAOS_LOAD_DIGEST} | KAOS_LOAD_RESOURCES;
	for (const char* const file : {"/work/program", "/work/program", "/work/copy"}) {
		loader::Image whole;
		e = l.load(file, whole, both);
		NEED(e == 0 && whole.id == a.id, uint64_t{e} << 32 | uint32_t(l.detail));
		NEED(std::memcmp(whole.digest, a.digest, sizeof a.digest) == 0, 0);
		check_resources(whole);
	}
	// What the text says is what the file says, and nobody can change it.
	uint64_t pages = 0;
	for (uint32_t i = 0; i < a.segment_count; i++) {
		const kaos_image_segment& g = a.segments[i];
		pages = g.memory == 0 ? g.page + (g.vaddr % 4096 + g.filesz + 4095) / 4096 : pages;
	}
	service::Mapped text;
	NEED(text.map(a.text, pages * 4096, KAOS_PROT_READ), 0);
	// A whole page of it: the first may begin with zeros that the file does not have.
	const size_t page = pages > 2 ? 4096 : 0;
	const std::string a_page(reinterpret_cast<const char*>(text.at) + page, 4096);
	const size_t in_file = program.find(a_page);
	NEED(in_file != std::string::npos, pages);
	for (const kaos_handle_t h : {a.text, a.image}) {
		kaos_cap_info i{};
		NEED(kcall(KAOS_SYS_CAP_INFO, h, reinterpret_cast<uint64_t>(&i)).status == KAOS_OK, 0);
		const uint32_t exec = h == a.text ? uint32_t{KAOS_RIGHT_MAP_EXEC} : 0U;
		NEED(i.rights == (uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_GRANT | exec), i.rights);
		NEED(kcall(KAOS_SYS_VM_MAP, service::own_domain(), h, 0, 1, 0,
		           uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE)
		             .status == KAOS_NO_RIGHTS,
		     0);
	}
	// The same file, and another with the same contents.
	NEED(l.load("/work/program", b) == 0 && b.id == a.id, b.id);
	NEED(l.load("/work/copy", b) == 0 && b.id == a.id, b.id);
	// A file of the boot image through its volume is what LOAD_BOOT gives.
	NEED(l.load(path, b) == 0 && b.id == boot.id, b.id);

	// Without EXECUTE it does not become code. Nor what is no image, no file, or not there.
	e = l.load("/work/program", b, 0, KAOS_FS_READ);
	NEED(e == KAOS_LOADER_NO_RIGHTS, e);
	e = l.load("/work/hello", b);
	NEED(e == KAOS_LOADER_NOT_AN_IMAGE, e);
	e = l.load("/work/docs", b);
	NEED(e == KAOS_LOADER_NO_FILE, e);
	uint32_t volume = 0;
	kaos_handle_t good = l.exported("/work/program", volume);
	for (const uint64_t wrong :
	     {uint64_t{0}, uint64_t{1}, uint64_t{2}, uint64_t{999}, ~uint64_t{0}}) {
		e = loader::load(l.loader, s.me, wrong, good, 0, b, detail);
		NEED(e == KAOS_LOADER_NO_VOLUME, wrong);
	}
	e = loader::load(l.loader, s.me, KAOS_VOLUME_BOOTFS, good, 0, b, detail);
	NEED(e == KAOS_LOADER_NO_FILE, e); // another volume's export

	// A badge of this program's own, with the value that a server's export would have. Nobody
	// calls it.
	const kaos_handle_t endpoint = kcall(KAOS_SYS_ENDPOINT_CREATE, 16).r1;
	kaos_handle_t fake = kcall(KAOS_SYS_BADGE_MINT, endpoint, uint64_t{1} << 62).r1;
	NEED(endpoint != 0 && fake != 0, 0);
	static std::atomic<uint32_t> calls_to_fake;
	NEED(service::spawn(
	         [](uint64_t at) {
		         for (;;) {
			         const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_RECV, at, 0, 0, 0, 0);
			         calls_to_fake +=
			             r.status == KAOS_OK && kaos_meta_from_kernel(r.r2) == 0 ? 1U : 0U;
			         (void)kcall(KAOS_SYS_IPC_REPLY, r.r4, 0, kaos_meta(0, 0));
		         }
	         },
	         endpoint, 90, "fake"),
	     0);
	e = loader::load(l.loader, s.me, volume, fake, 0, b, detail);
	NEED(e == KAOS_LOADER_NO_FILE, e);
	pause_ms(100);
	NEED(calls_to_fake.load() == 0, calls_to_fake.load());

	// Written in place: the next load has the new one, and who has the old keeps it.
	const char old = a_page.back(), other = old == 'x' ? 'y' : 'x';
	l.write("/work/program", std::string(1, other), in_file + 4095);
	NEED(l.load("/work/program", b) == 0 && b.id != a.id, b.id);
	NEED(char(text.at[page + 4095]) == old, uint64_t(text.at[page + 4095]));
	service::Mapped later;
	NEED(later.map(b.text, text.size, KAOS_PROT_READ) && char(later.at[page + 4095]) == other, 0);
	NEED(l.load("/work/copy", b) == 0 && b.id == a.id, b.id);

	// A session's executable: only one that the opener uses, and then the session uses it too.
	kaos_handle_t team = 0, second = 0;
	NEED(loader::open_session(l.loader, s.me, 0, 1234, a.id + 1000, team) ==
	         KAOS_LOADER_BAD_REQUEST,
	     0);
	NEED(loader::open_session(l.loader, s.me, 0, 1234, a.id, team) == 0, 0);
	e = loader::open_session(team, s.me, 0, 1235, a.id, second);
	NEED(e == 0, e);
	NEED(loader::release(team, s.me, a.id) == 0, 0);
	NEED(loader::open_session(team, s.me, 0, 1236, a.id, second) == KAOS_LOADER_BAD_REQUEST, 0);

	// A program from the volume runs.
	kaos_handle_t copy = l.exported("/work/copy", volume);
	Launches launches;
	launches.request.boot_name = nullptr;
	launches.request.exe_volume = volume;
	launches.request.exe_file = copy;
	launch::Team child = launches.start("run=fine");
	NEED(launches.end_of(child) == 0, 0);
	service::close(good);
	service::close(copy);
}

// `launch.swap` (LLD-03.1 §8): the file changes between the load, at which a policy looks, and the
// start. What runs is what was loaded. The program finds SWAP=<offset in its text's memory>,
// <address in the image>:<byte there>. On the target it looks at itself as it is mapped; the
// host's program is the host's own, so there it looks at the memory that it was given.
#if defined(__KAOS__)
extern "C" const char __ehdr_start[]; // the linker's: where the image is
#endif
void child_swap()
{
	const char* const swap = self().startup.environment("SWAP");
	NEED(swap != nullptr, 0);
	char* end = nullptr;
	const size_t at = std::strtoul(swap, &end, 10);
	NEED(*end == ',', at);
	const size_t address = std::strtoul(end + 1, &end, 10);
	NEED(*end == ':', address);
#if defined(__KAOS__)
	const char is = *const_cast<const volatile char*>(__ehdr_start + address);
#else
	service::Mapped text;
	NEED(text.map(self().startup.slot(KAOS_SLOT_EXE_TEXT), at + 1, KAOS_PROT_READ), at);
	const char is = char(text.at[at]);
#endif
	NEED(is == end[1], uint64_t(is));
}
void launch_swap()
{
	Space s;
	wait_top(s, {"work"});
	Loads l{.s = s};
	static constexpr char kPath[] = "/work/swap";
	const fs::Fid self_file = s.open(self().startup.exe_path());
	const std::string program = s.read(self_file);
	s.close(self_file);
	l.write(kPath, program);
	loader::Image image;
	NEED(l.load(kPath, image) == 0, l.detail);
	uint64_t pages = 0;
	for (uint32_t i = 0; i < image.segment_count; i++) {
		const kaos_image_segment& g = image.segments[i];
		pages = g.memory == 0 ? g.page + (g.vaddr % 4096 + g.filesz + 4095) / 4096 : pages;
	}
	const size_t page = pages > 2 ? 4096 : 0, at = page + 4095; // of the text
	service::Mapped text;
	NEED(text.map(image.text, pages * 4096, KAOS_PROT_READ), 0);
	const size_t in_file =
	    program.find(std::string(reinterpret_cast<const char*>(text.at) + page, 4096));
	NEED(in_file != std::string::npos, pages);
	const char old = char(text.at[at]), other = old == 'x' ? 'y' : 'x';
	uint64_t address = 0;
	for (uint32_t i = 0; i < image.segment_count; i++) {
		const kaos_image_segment& g = image.segments[i];
		if (g.memory == 0 && page / 4096 >= g.page &&
		    page < uint64_t{g.page} * 4096 + g.vaddr % 4096 + g.filesz) {
			address = g.vaddr - g.vaddr % 4096 + at - uint64_t{g.page} * 4096;
		}
	}
	NEED(address != 0, page);

	uint32_t volume = 0;
	kaos_handle_t file = l.exported(kPath, volume);
	Launches launches;
	launches.request.boot_name = nullptr;
	launches.request.exe_volume = volume;
	launches.request.exe_file = file;
	struct Swap {
		const Loads& loads;
		std::string data;
		uint64_t at;
	};
	const auto run = [&](char approved, Swap swap) {
		const std::string is =
		    "SWAP=" + std::to_string(at) + "," + std::to_string(address) + ":" + approved;
		const char* const env[] = {is.c_str()};
		launches.request.envp = env;
		launches.request.envc = 1;
		launches.between_context = &swap;
		launches.between = [](void* context) {
			const Swap& to = *static_cast<const Swap*>(context);
			to.loads.write(kPath, to.data, to.at);
		};
		launch::Team child = launches.start("run=child-swap");
		NEED(launches.end_of(child) == 0, uint64_t(approved));
	};
	run(old, {l, std::string(1, other), in_file + 4095}); // another program
	run(other, {l, "no program", 0});                     // which is what is loaded now; then none
	NEED(l.load(kPath, image) == KAOS_LOADER_NOT_AN_IMAGE, 0);
	service::close(file);
}

#if defined(__KAOS__)
// Only the target has a runtime_loader. A program of a volume that is started with mounts, as a
// launcher starts it: its libraries are files (LLD-10.5 §4.6).
constexpr char kApp[] = "/work/app/program";

// The program: it has files open in the session that runtime_loader uses too.
void child_libraries()
{
	const Startup& startup = self().startup;
	const kaos_startup_header& h = startup.header();
	fs::Namespace ns(startup.slot(KAOS_SLOT_VFS));
	for (uint32_t i = 0; i < h.mount_count; i++) {
		const kaos_startup_mount& m = startup.mounts()[i];
		NEED(ns.add_mount(startup.string(m.path), uint32_t(m.volume), startup.slot(m.slot)) == 0,
		     i);
	}
	Space s{.ns = ns};
	std::vector<fs::Fid> held;
	for (uint32_t i = 0; i < 100; i++) {
		held.push_back(s.open("/work/hello"));
		NEED(held.back(), uint64_t(uint32_t(s.last)));
	}
	// struct link_map's beginning.
	struct Link {
		uint64_t address;
		const char* name;
	};
	const auto* const cxx = static_cast<const Link*>(dlopen("libc++.so.1", RTLD_NOW | RTLD_NOLOAD));
	NEED(cxx != nullptr, 0);
	const std::string want = startup.environment("WANT") + std::string("/libc++.so.1");
	if (cxx->name != want) {
		Line() << "libc++ is " << cxx->name;
	}
	NEED(cxx->name == want, 0);

	for (uint32_t round = 0; round < 3; round++) {
		void* const extra = dlopen("/work/app/extra.so", RTLD_NOW);
		NEED(extra != nullptr, round);
		const auto answer = reinterpret_cast<int (*)()>(dlsym(extra, "private_answer"));
		NEED(answer != nullptr && answer() == 0, round);
		NEED(dlclose(extra) == 0, round);
		NEED(dlopen("/work/app/none.so", RTLD_NOW) == nullptr, round);
		NEED(dlopen("/work/hello", RTLD_NOW) == nullptr, round);
	}
	for (const fs::Fid f : held) {
		NEED(s.read(f) == "hello from the test", f.number);
	}
}

void kfs_libraries()
{
	constexpr uint32_t kMountRights = uint32_t{KAOS_FS_READ} | KAOS_FS_EXECUTE | KAOS_FS_EXPORT;
	constexpr int32_t kNotAnExecutable = INT32_MIN + 0x1302, kMissingSymbol = INT32_MIN + 0x1304;
	Space s;
	wait_top(s, {"work"});
	Loads l{.s = s};
	const auto copy = [&](const std::string& from, const std::string& to) {
		const fs::Fid f = s.open(from);
		NEED(f, uint64_t(uint32_t(s.last)));
		const std::string data = s.read(f);
		s.close(f);
		l.write(to, data);
	};
	for (const char* d : {"/work/app", "/work/app/lib", "/work/more"}) {
		const fs::Fid f = s.open(d, KAOS_FS_READ | KAOS_FS_WRITE | KAOS_FS_CREATE,
		                         KAOS_FS_WALK_CREATE | KAOS_FS_WALK_MAKE_DIR);
		NEED(f, uint64_t(uint32_t(s.last)));
		s.close(f);
	}
	copy(self().startup.exe_path(), kApp);
	copy("/system/lib/libprivate_kit.so", "/work/app/extra.so");
	copy("/system/test/needs-private", "/work/app/needs-private");

	uint32_t root = 0, other = 0, volume = 0;
	kaos_handle_t all = l.exported("/", root, kMountRights);
	kaos_handle_t no_code = l.exported("/", other, uint32_t{KAOS_FS_READ} | KAOS_FS_EXPORT);
	launch::MountSpec mount{
	    .path = "/", .directory = all, .rights = kMountRights, .flags = 0, .volume = root};
	Launches launches;
	launch::Request& q = launches.request;
	q.boot_name = nullptr;
	q.flags = 0;
	q.mounts = &mount;
	q.mount_count = 1;
	kaos_handle_t file = 0, vfs = 0;
	const auto start = [&](const char* path, const char* want, uint32_t flags = 0) {
		service::close(file);
		file = l.exported(path, volume);
		// Each team has a session of its own with the vfs, and so its own fid numbers.
		service::close(vfs);
		words()[0] = 0;
		words()[1] = 79;
		const kaos_sysret r =
		    kaos_syscall_short(KAOS_SYS_IPC_CALL, self().startup.slot(KAOS_SLOT_VFS),
			                   KAOS_VFS_SESSION, kaos_meta(2, 0), 0, 0);
		NEED(r.status == KAOS_OK && r.r1 == KAOS_FS_DONE && kaos_meta_recv_caps(r.r2) == 1, r.r1);
		vfs = words()[0];
		q.vfs = {.badge = vfs, .ready = true};
		const std::string expected = std::string("WANT=") + want;
		const char* const env[] = {expected.c_str(), "KAOS_LIBRARY_PATH=/work/none:/work/more"};
		q.exe_file = file;
		q.exe_volume = volume;
		q.path = path;
		q.flags = flags;
		q.envp = env;
		q.envc = 2;
		return launches.start("run=child-libraries");
	};
	const auto says = [](const launch::Failure& why, int32_t error, const char* text) {
		if (int32_t(why.error) != error || std::strstr(why.text, text) == nullptr) {
			Line() << "why: " << why.text;
		}
		NEED(int32_t(why.error) == error && std::strstr(why.text, text) != nullptr, why.error);
	};

	launch::Team t = start(kApp, "/system/lib");
	NEED(launches.end_of(t) == 0, 0);
	// The program's own directory comes first, whatever is in it.
	l.write("/work/app/lib/libc++.so.1", "no library");
	t = start(kApp, "");
	says(launches.failure_of(t), kNotAnExecutable, "libc++.so.1: ");
	copy("/system/lib/libc++.so.1", "/work/app/lib/libc++.so.1");
	t = start(kApp, "/work/app/lib");
	NEED(launches.end_of(t) == 0, 0);
	// KAOS_LIBRARY_PATH before that, and only for a trusted tool.
	copy("/system/lib/libc++.so.1", "/work/more/libc++.so.1");
	t = start(kApp, "/work/more", KAOS_STARTUP_TRUSTED_TOOL);
	NEED(launches.end_of(t) == 0, 0);
	// A namespace without EXECUTE has files and no libraries.
	mount.directory = no_code;
	mount.rights = uint32_t{KAOS_FS_READ} | KAOS_FS_EXPORT;
	t = start(kApp, "");
	says(launches.failure_of(t), kNotAnExecutable, loader::error_text(KAOS_LOADER_NO_RIGHTS));
	mount.directory = all;
	mount.rights = kMountRights;

	// `abi.private` (LLD-11.1 §8).
	t = start("/system/test/needs-private", "");
	NEED(launches.end_of(t) == 0, 0);
	t = start("/work/app/needs-private", "");
	says(launches.failure_of(t), kMissingSymbol, "KAOS_PRIVATE");
	for (kaos_handle_t* h : {&file, &all, &no_code, &vfs}) {
		service::close(*h);
	}
}
#endif

// ---- The log and the crash reports as files (LLD-03.7 §8) ----

constexpr char kReports[] = "/home/config/settings/debug/crash_reports";

// Each line in turn, whatever the daemon does meanwhile.
void log_lines(uint32_t from, uint32_t to, size_t size, uint32_t priority = 6)
{
	log::Writer log(self().startup.slot(KAOS_SLOT_SYSLOG));
	const Caller me = service::me();
	for (uint32_t i = from; i < to; i++) {
		std::string text = "line " + std::to_string(i) + ".";
		text.resize(std::max(size, text.size()), '-');
		until_done([&] { return log.write(me, priority, {text.data(), text.size()}); });
	}
}
// All that the files have, the oldest first; and how many files there are.
std::string log_text(Space& s, uint32_t* files = nullptr, size_t* most = nullptr)
{
	std::string all;
	for (uint32_t n = 6; n-- != 0;) {
		const fs::Fid f =
		    s.open(std::string("/var/log/syslog") + (n != 0 ? "." + std::to_string(n) : ""));
		if (!f) {
			continue;
		}
		const std::string text = s.read(f);
		s.close(f);
		NEED(!text.empty() && text.back() == '\n', n);
		if (files != nullptr) {
			++*files;
			*most = std::max(*most, text.size());
		}
		all += text;
	}
	return all;
}
uint32_t count_of(const std::string& in, const std::string& what)
{
	uint32_t n = 0;
	for (size_t at = in.find(what); at != std::string::npos; at = in.find(what, at + 1)) {
		n++;
	}
	return n;
}
void wait_logged(Space& s, const std::string& what)
{
	until_done([&] {
		const fs::Fid f = s.open("/var/log/syslog");
		if (!f) {
			return false;
		}
		// The server may be away, and then the log is not to be read.
		kaos_node_info info{};
		Session& session = *s.ns.session(s.me, f.volume);
		bool found = false;
		if (session.stat(s.me, f.number, info) == 0) {
			std::string text(info.size, 0);
			for (size_t at = 0, done = 0; at < text.size(); at += done) {
				const auto rest = std::as_writable_bytes(std::span(text).subspan(at));
				if (session.read(s.me, f.number, at, rest, done) != 0 || done == 0) {
					text.resize(at);
				}
			}
			found = text.find(what) != std::string::npos;
		}
		(void)s.ns.close(s.me, f);
		return found;
	});
}
// Each of the lines once and in order, from the first that is still there.
void in_order(const std::string& text, uint32_t first, uint32_t to)
{
	uint32_t want = first;
	for (size_t at = text.find(" t: line "); at != std::string::npos;
	     at = text.find(" t: line ", at + 1)) {
		const auto n = uint32_t(std::strtoul(&text[at + 9], nullptr, 10));
		NEED(n == want, uint64_t{want} << 32 | n);
		want++;
	}
	NEED(want == to, want);
	NEED(count_of(text, " lines are lost") == 0, 0);
	NEED(text.find('\0') == std::string::npos, text.find('\0'));
}

// `log.rotate` and `log.early`: the test's files have 32 KiB.
void log_files()
{
	Space s;
	wait_top(s, {"work", "home", "var"});
	log_lines(0, 1, 40);
	wait_logged(s, "line 0.");
	std::string text = log_text(s);
	NEED(count_of(text, "init: syslog_daemon is ready after ") == 1, 0); // before any volume
	NEED(text.find(" kernel: ") != std::string::npos, 0);
	constexpr uint32_t kLines = 900;
	log_lines(1, kLines, 200);
	wait_logged(s, "line " + std::to_string(kLines - 1) + ".");
	uint32_t files = 0;
	size_t most = 0;
	text = log_text(s, &files, &most);
	NEED(files == 5 && most <= 32768, most);
	const size_t at = text.find(" t: line ");
	NEED(at != std::string::npos, 0);
	const auto first = uint32_t(std::strtoul(&text[at + 9], nullptr, 10));
	NEED(first > 100 && first < 600, first); // the oldest went
	in_order(text, first, kLines);
}

// `log.early` with the real kernel: the file begins with what was before any volume.
void log_early()
{
	Space s;
	wait_top(s, {"work", "home", "var"});
	log_lines(0, 1, 40);
	wait_logged(s, "line 0.");
	const std::string text = log_text(s);
	NEED(count_of(text, "init: syslog_daemon is ready after ") == 1, 0);
	NEED(count_of(text, "init: loader is ready after ") == 1, 0);
	NEED(text.find("init: syslog_daemon is ready") < text.find("line 0."), 0);
	// The vfs's share for the only server: an eighth of the machine's 1 or 2 GiB (LLD-06.8 §2).
	NEED(count_of(text, "kfs: a cache of 128 MiB") + count_of(text, "kfs: a cache of 256 MiB") == 1,
	     0);
}

// `log.restart`: the daemon ends, and then the volume's server, with lines that no sync has seen.
void log_restart()
{
	Space s;
	wait_top(s, {"work", "home", "var"});
	log_lines(0, 200, 60);
	wait_logged(s, "line 199.");
	const Caller me = service::me();
	(void)log::Writer(self().startup.slot(KAOS_SLOT_SYSLOG)).write(me, 6, "die!");
	log_lines(200, 300, 60);
	wait_logged(s, "line 299.");
	in_order(log_text(s), 0, 300);
	for (uint32_t round = 0; round < 2; round++) {
		const uint32_t from = 300 + 200 * round;
		// Synced, with an error; then some that are not.
		log_lines(from, from + 1, 60, KAOS_LOG_LEVEL_ERROR);
		wait_logged(s, "line " + std::to_string(from) + ".");
		pause_ms(500);
		log_lines(from + 1, from + 100, 60);
		wait_logged(s, "line " + std::to_string(from + 99) + ".");
		NEED(!s.open("/work/die!"), round);
		log_lines(from + 100, from + 200, 60);
		wait_logged(s, "line " + std::to_string(from + 199) + ".");
		in_order(log_text(s), 0, from + 200);
	}
	// The kernel's records were read twice, and written once.
	NEED(count_of(log_text(s), "init: loader is ready after ") == 1, 0);
}

// `log.block`: 8 teams of these write while the volume hangs.
constexpr uint32_t kManyLines = 1250;
void log_many()
{
	log::Writer log(self().startup.slot(KAOS_SLOT_SYSLOG));
	const Caller me = service::me();
	uint32_t late = 0;
	for (uint32_t i = 0; i < kManyLines; i++) {
		const uint64_t from = now();
		(void)log.write(me, 6, "many");
		// The call has a deadline of 10 ms; the rest is this host's.
		late += now() - from > 50'000'000 ? 1 : 0;
	}
	NEED(late < kManyLines / 100, late);
	pause_ms(1000); // so that the rate lets one through, which says how many were not
	bool taken = false;
	for (uint32_t i = 0; !taken && i < 20; i++) { // each has the 10 ms, on a host that may be slow
		taken = log.write(me, 6, "end of many");
		pause_ms(taken ? 0 : 100);
	}
	NEED(taken, 0);
}
void hang_beside(uint64_t /*argument*/)
{
	Space of_mine;
	(void)of_mine.open("/work/hang!");
	for (;;) {
		pause_ms(100'000);
	}
}
void log_block()
{
	Space s;
	wait_top(s, {"work", "home", "var"});
	log_lines(0, 1, 40);
	wait_logged(s, "line 0.");
	NEED(service::spawn(hang_beside, 0, 20, "hang"), 0);
	pause_ms(200);
	const uint64_t from = now();
	Launches l;
	l.request.syslog = {self().startup.slot(KAOS_SLOT_SYSLOG)};
	launch::Team teams[8];
	for (launch::Team& t : teams) {
		t = l.start("run=log-many");
	}
	for (launch::Team& t : teams) {
		NEED(l.end_of(t) == 0, 0);
	}
	NEED(now() - from < 12 * kSecond, now() - from); // the volume hangs still
	until_done([&] { return s.open("/work/hello"); });
	log_lines(1, 2, 40);
	wait_logged(s, "line 1.");
	// Each record is there, or somebody counted it.
	uint64_t there = 0, lost = 0;
	const std::string text = log_text(s);
	for (size_t at = 0; at < text.size();) {
		const size_t end = text.find('\n', at);
		const std::string line = text.substr(at, end - at);
		at = end + 1;
		there += line.ends_with(": many") || line.ends_with("end of many") ? 1 : 0;
		const size_t n = line.find("]: ");
		if (line.ends_with(" records of this program are lost")) {
			lost += std::strtoull(&line[n + 3], nullptr, 10);
		} else if (line.find(" lines are lost: ") != std::string::npos) {
			lost += std::strtoull(&line[line.find(": ") + 2], nullptr, 10);
		}
	}
	const uint64_t sent = uint64_t{8} * (kManyLines + 1);
	// The daemon's own lines may be among the lost, and what a team lost, if that line was.
	Line() << "there " << there << " lost " << lost;
	NEED(there >= 900 && lost > 6000 && there + lost < sent + 100, there + lost);
}

struct Reports {
	Launches l;
	Reports()
	{
		l.request.syslog = {self().startup.slot(KAOS_SLOT_SYSLOG)};
		l.request.debug = {self().named("service:debug_server")};
	}
	uint64_t crash()
	{
		const uint64_t from = now();
		launch::Team t = l.start("crash");
		NEED(!t.no_debug && !t.no_log, t.no_debug);
		NEED(l.end_of(t) == int64_t{KAOS_EXIT_SIGNALED} + 11, 0);
		return now() - from;
	}
};

// The report of a crash is a file, and the oldest files go.
void crash_files()
{
	Space s;
	wait_top(s, {"work", "home", "var"});
	std::string path;
	for (const char* part : {"/home", "/config", "/settings", "/debug", "/crash_reports"}) {
		path += part;
		if (path == "/home") {
			continue;
		}
		const fs::Fid f = s.open(path, KAOS_FS_READ | KAOS_FS_WRITE | KAOS_FS_CREATE,
		                         KAOS_FS_WALK_CREATE | KAOS_FS_WALK_MAKE_DIR);
		NEED(f, uint64_t(uint32_t(s.last)));
		s.close(f);
	}
	NEED(path == kReports, 0);
	for (uint32_t i = 0; i < 55; i++) {
		const fs::Fid f = s.open(path + "/old-" + std::to_string(i) + ".report",
		                         kReadWrite | KAOS_FS_WRITE_ATTR, KAOS_FS_WALK_CREATE);
		NEED(f, uint64_t(uint32_t(s.last)));
		kaos_node_info with{};
		with.modified = int64_t(1000 + i) * 1'000'000'000;
		NEED(s.ns.session(s.me, f.volume)->set_stat(s.me, f.number, KAOS_FS_SET_MODIFIED, with) ==
		         0,
		     i);
		s.close(f);
	}
	const fs::Fid other = s.open(path + "/letter", kReadWrite, KAOS_FS_WALK_CREATE);
	NEED(other, 0);
	s.close(other);
	Reports r;
	(void)r.crash();
	std::set<std::string> names;
	std::string report;
	until_done([&] {
		names.clear();
		report.clear();
		const fs::Fid d = s.open(path);
		for (const auto& [name, type] : s.list(d)) {
			names.insert(name);
			report = !name.starts_with("old-") && name.ends_with(".report") ? name : report;
		}
		s.close(d);
		return !report.empty() && names.size() == 51;
	});
	NEED(names.contains("letter") && names.contains("old-54.report") &&
	         names.contains("old-6.report") && !names.contains("old-5.report"),
	     names.size());
	kaos_node_info info{};
	const fs::Fid f = s.open(path + "/" + report, KAOS_FS_READ, 0, &info);
	NEED(f && (info.mode & 0777) == 0600, info.mode);
	const std::string text = s.read(f);
	NEED(text.starts_with("KaOS crash report 1\n== crash\n") && text.ends_with("\n== end\n"),
	     text.size());
	NEED(text.find("signal: SEGV 11") != std::string::npos, 0);
	NEED(text.find("\n== images\n") != std::string::npos, 0);
	NEED(count_of(text, "\n== log\n") == 1, 0);
	wait_logged(s, path + "/" + report);
}

// `crash.vfs`: while the volume hangs a program's end does not wait for its report.
void crash_hang()
{
	Space s;
	wait_top(s, {"work", "home", "var"});
	Reports r;
	(void)r.crash(); // so that the first one's start is not in the time
	until_done([&] {
		const fs::Fid d = s.open(kReports);
		const bool there = d && !s.list(d).empty();
		if (d) {
			s.close(d);
		}
		return there;
	});
	NEED(service::spawn(hang_beside, 0, 20, "hang"), 0);
	pause_ms(200);
	for (uint32_t i = 0; i < 3; i++) {
		const uint64_t took = r.crash();
		NEED(took < 3 * kSecond, took);
	}
}

// `crash.vfs`, its first half: the vfs itself faults. `init` ends it and starts it again; a crash
// in between is not held up, and the log and the reports go on in the files of before.
void crash_vfs()
{
	const auto reports = [](Space& s) {
		const fs::Fid d = s.open(kReports);
		const size_t n = d ? s.list(d).size() : 0;
		if (d) {
			s.close(d);
		}
		return n;
	};
	Reports r;
	{
		Space s;
		wait_top(s, {"work", "home", "var"});
		log_lines(0, 50, 60);
		wait_logged(s, "line 49.");
		(void)r.crash();
		until_done([&] { return reports(s) == 1; });
		wait_logged(s, "crash_reports/"); // it can be read before it is safe; this is said after
		NEED(!s.open("/die!"), 0);
	}
	const uint64_t took = r.crash();
	NEED(took < 3 * kSecond, took);
	log_lines(50, 100, 60);
	renew_namespace();
	Space s;
	wait_top(s, {"work", "home", "var"});
	wait_logged(s, "line 99.");
	in_order(log_text(s), 0, 100);
	(void)r.crash();
	// The one of between has a file only if the vfs was back in time; else the log has it.
	until_done([&] { return reports(s) >= 2; });
}

// `cache.unmapped` for a program that is killed: it stored into a mapping and never unmapped it.
void kfs_mapped_dies()
{
	Space s;
	wait_top(s, {"work"});
	const fs::Fid f = s.open("/work/left", kReadWrite, KAOS_FS_WALK_CREATE);
	NEED(f, uint64_t(uint32_t(s.last)));
	write_all(*s.ns.session(s.me, f.volume), f.number, kfs_pattern(size_t{3} * 4096, 2));
	const Mapping m = map_of(s, f, kReadWrite, 0);
	NEED(s.open("/work/mapped", kReadWrite, KAOS_FS_WALK_CREATE), 0);
	until_done([&] { return bool(s.open("/work/die")); });
	m.at[4096 + 3] = '!';
	(void)kcall(KAOS_SYS_DOMAIN_KILL, self().startup.slot(KAOS_SLOT_DOMAIN), 9);
}
void kfs_mapped()
{
	Space s;
	wait_top(s, {"work"});
	until_done([&] { return bool(s.open("/work/mapped")); });
	uint64_t before = 0, after = 0;
	NEED((flags_of(s, "/work/left", &before) & KAOS_NODE_UNSTABLE) != 0, 0);
	NEED(s.open("/work/die", kReadWrite, KAOS_FS_WALK_CREATE), 0);
	until_done([&] { return (flags_of(s, "/work/left", &after) & KAOS_NODE_UNSTABLE) == 0; });
	std::string all = kfs_pattern(size_t{3} * 4096, 2);
	all[4096 + 3] = '!';
	NEED(after > before && text_of(s, "/work/left") == all, after);
}

void kfs_files()
{
	Space s;
	wait_top(s, {"work"});
	NEED(text_of(s, "/work/hello") == "hello from the test", 0);
	NEED(text_of(s, "/work/docs/deep") == kfs_pattern(20000, 3), 0);
	fs::Fid f = s.open("/work/data.bin", kReadWrite, KAOS_FS_WALK_CREATE);
	NEED(f, uint64_t(uint32_t(s.last)));
	Session& session = *s.ns.session(s.me, f.volume);
	std::string data = kfs_pattern(3 * kMiB, 1);
	write_all(session, f.number, data);
	NEED(read_all(session, f.number) == data, 0);

	Mapping low = map_of(s, f, kReadWrite, 100), high = map_of(s, f, kReadWrite, 2 * kMiB + 5);
	NEED(low.first == 0 && low.bytes == 2 * kMiB, low.bytes);
	NEED(high.first == 2 * kMiB && high.bytes == kMiB, high.bytes);
	NEED(same(low, data, 0, 2 * kMiB) && same(high, data, 2 * kMiB, kMiB), 0);
	NEED((flags_of(s, "/work/data.bin") & KAOS_NODE_UNSTABLE) != 0, 0);
	// A store on each side of the border, and read() has both.
	low.at[2 * kMiB - 1] = 'X';
	high.at[0] = 'Y';
	std::vector<std::byte> two(2);
	size_t done = 0;
	NEED(session.read(s.me, f.number, 2 * kMiB - 1, two, done) == 0 && done == 2, done);
	NEED(char(two[0]) == 'X' && char(two[1]) == 'Y', 0);
	// write() over the border, and the mappings have it.
	const std::string over = "pq";
	NEED(session.write(s.me, f.number, 2 * kMiB - 1, bytes(over), done) == 0 && done == 2, done);
	NEED(low.at[2 * kMiB - 1] == 'p' && high.at[0] == 'q', 0);
	low.at[4096 * 9 + 7] = '#'; // one that only a commit's look finds
	data[2 * kMiB - 1] = 'p';
	data[2 * kMiB] = 'q';
	data[4096 * 9 + 7] = '#';
	const fs::status_t synced = session.sync(s.me, f.number, false);
	NEED(synced == 0, uint64_t(uint32_t(synced)));
	NEED(read_all(session, f.number) == data, 0);
	uint64_t version = 0, later = 0;
	NEED((flags_of(s, "/work/data.bin", &version) & KAOS_NODE_UNSTABLE) != 0, 0);

	// The fid goes first, then the mappings. The next commit's look finds nobody.
	s.close(f);
	NEED((flags_of(s, "/work/data.bin") & KAOS_NODE_UNSTABLE) != 0, 0);
	high.at[17] = '%';
	data[2 * kMiB + 17] = '%';
	unmap(low);
	unmap(high);
	for (const uint64_t until = now() + 100 * kSecond;
	     (flags_of(s, "/work/data.bin", &later) & KAOS_NODE_UNSTABLE) != 0; pause_ms(200)) {
		NEED(now() < until, 0);
	}
	NEED(later > version, later); // the last stores gave it a new one
	NEED(text_of(s, "/work/data.bin") == data, 0);

	// The third segment begins at 1 GiB: a file with a hole before it, mapped for reading.
	const fs::Fid g = s.open("/work/sparse", kReadWrite, KAOS_FS_WALK_CREATE);
	NEED(g, uint64_t(uint32_t(s.last)));
	const std::string end = "end";
	NEED(session.write(s.me, g.number, 1024 * kMiB - 1, bytes(end), done) == 0 && done == 3, done);
	const uint64_t last = (1024 * kMiB - 2 * kMiB) / 4096 - 16;
	Mapping middle = map_of(s, g, KAOS_FS_READ, 1024 * kMiB - 1, last, 16),
	        third = map_of(s, g, KAOS_FS_READ, 1024 * kMiB, 0, 1);
	NEED(middle.first == 2 * kMiB && third.first == 1024 * kMiB && third.bytes == 4096,
	     third.bytes);
	NEED(middle.at[16 * 4096 - 1] == 'e' && third.at[0] == 'n' && third.at[1] == 'd', 0);
	NEED(middle.at[0] == 0 && middle.at[4096 * 3 + 5] == 0, 0); // the hole
	unmap(middle);
	unmap(third);
	// A mapping for writing needs the right to write, and a directory has no pages.
	const fs::Fid reader = s.open("/work/hello");
	uint64_t first = 0, size = 0;
	kaos_handle_t none = 0;
	NEED(session.map(s.me, reader.number, kReadWrite, 0, first, size, none) != 0 && none == 0, 0);
	const fs::Fid dir = s.open("/work/docs");
	NEED(session.map(s.me, dir.number, KAOS_FS_READ, 0, first, size, none) != 0 && none == 0, 0);
}

// `cache.supplied-dirty` and the budget (§4.4, §4.6): much more than the cache may hold is
// written in whole pages, read while it is dirty, and read again when it has been to the disk.
void kfs_pressure()
{
	Space s;
	wait_top(s, {"work"});
	const fs::Fid f = s.open("/work/large", kReadWrite, KAOS_FS_WALK_CREATE);
	NEED(f, uint64_t(uint32_t(s.last)));
	Session& session = *s.ns.session(s.me, f.volume);
	const std::string data = kfs_pattern(6 * kMiB, 2);
	write_all(session, f.number, data);
	NEED(read_all(session, f.number, 8 * kMiB) == data, 0);
	NEED(session.sync(s.me, f.number, false) == 0, 0);
	NEED(read_all(session, f.number, 8 * kMiB) == data, 1);
	// A mapping under the same pressure: every page comes when it is touched.
	Mapping m = map_of(s, f, KAOS_FS_READ, 2 * kMiB);
	NEED(m.bytes == 4 * kMiB, m.bytes);
	for (size_t at = 0; at < m.bytes; at += size_t{4096} * 37) {
		NEED(m.at[at] == uint8_t(data[2 * kMiB + at]), at);
	}
	unmap(m);
}

// `cache.fault-storm`: many threads fault on one page at the same time, and each gets it.
struct Storm {
	Mapping m;
	std::atomic<uint32_t> right{0}, wrong{0};
	uint8_t want = 0;
};
Storm* g_storm;
void storm_thread(uint64_t)
{
	if (g_storm->m.at[4096 * 5 + 9] == g_storm->want) {
		g_storm->right++;
	} else {
		g_storm->wrong++;
	}
	for (;;) { // a thread of spawn() is one for good
		pause_ms(1000);
	}
}
void kfs_storm()
{
	constexpr uint32_t kThreads = 200;
	Space s;
	wait_top(s, {"work"});
	const fs::Fid f = s.open("/work/storm", kReadWrite, KAOS_FS_WALK_CREATE);
	NEED(f, uint64_t(uint32_t(s.last)));
	Session& session = *s.ns.session(s.me, f.volume);
	const std::string data = kfs_pattern(size_t{64} * 1024, 4);
	write_all(session, f.number, data);
	NEED(session.sync(s.me, f.number, false) == 0, 0);
	// More than the cache holds goes through it: the file's pages are no longer there.
	const fs::Fid other = s.open("/work/filler", kReadWrite, KAOS_FS_WALK_CREATE);
	write_all(session, other.number, kfs_pattern(3 * kMiB, 5));
	NEED(session.sync(s.me, other.number, false) == 0, 0);
	static Storm storm;
	storm.m = map_of(s, f, KAOS_FS_READ, 0);
	storm.want = uint8_t(data[4096 * 5 + 9]);
	g_storm = &storm;
	for (uint32_t i = 0; i < kThreads; i++) {
		NEED(service::spawn(storm_thread, i, 20, "kfs.storm"), i);
	}
	for (const uint64_t until = now() + 100 * kSecond; storm.right + storm.wrong < kThreads;
	     pause_ms(20)) {
		NEED(now() < until, storm.right);
	}
	NEED(storm.right == kThreads && storm.wrong == 0, storm.wrong);
}

// `kfs.stall` (LLD-06.4 §8): one program syncs, on a disk that is slow; another reads, asks and
// writes meanwhile, and does not wait behind it.
void kfs_stall_sync()
{
	Space s;
	wait_top(s, {"work"});
	const fs::Fid f = s.open("/work/synced", kReadWrite, KAOS_FS_WALK_CREATE);
	NEED(f, uint64_t(uint32_t(s.last)));
	Session& session = *s.ns.session(s.me, f.volume);
	until_done([&] { return bool(s.open("/work/begin")); });
	for (uint32_t n = 0; n < 15; n++) {
		write_all(session, f.number, kfs_pattern(50'000, n));
		NEED(session.sync(s.me, f.number, false) == 0, n);
	}
	NEED(s.open("/work/end", kReadWrite, KAOS_FS_WALK_CREATE), 0);
}
void kfs_stall()
{
	Space s;
	wait_top(s, {"work"});
	const fs::Fid f = s.open("/work/busy", kReadWrite, KAOS_FS_WALK_CREATE);
	NEED(f, uint64_t(uint32_t(s.last)));
	Session& session = *s.ns.session(s.me, f.volume);
	write_all(session, f.number, kfs_pattern(20'000, 9));
	NEED(session.sync(s.me, f.number, false) == 0, 0);
	NEED(s.open("/work/begin", kReadWrite, KAOS_FS_WALK_CREATE), 0);
	uint32_t slow = 0, rounds = 0;
	const uint64_t from = now();
	for (; !s.open("/work/end"); rounds++) {
		NEED(now() < from + 100 * kSecond, rounds);
		const uint64_t start = now();
		std::vector<std::byte> piece(500);
		size_t done = 0;
		kaos_node_info info{};
		NEED(session.read(s.me, f.number, 1000, piece, done) == 0 && done == 500, done);
		NEED(session.stat(s.me, f.number, info) == 0 && info.size == 20'000, info.size);
		NEED(session.write(s.me, f.number, 1000, piece, done) == 0, done);
		slow += now() - start > kSecond / 5 ? 1 : 0; // a commit takes 300 ms here
		pause_ms(1);
	}
	NEED(now() - from > kSecond, now() - from); // there was something to wait for
	NEED(slow <= 1, slow);
}

// `fs.restart` and `fs.version` with the real server (LLD-06.2 §8): it ends as by a fault. What
// a sync promised is there, the fids go on, and no content of after has a data_version of
// before.
void kfs_restart()
{
	Space s;
	wait_top(s, {"work"});
	const fs::Fid kept = s.open("/work/kept", kReadWrite, KAOS_FS_WALK_CREATE);
	NEED(kept, uint64_t(uint32_t(s.last)));
	Session& session = *s.ns.session(s.me, kept.volume);
	const std::string data = kfs_pattern(150'000, 6);
	write_all(session, kept.number, data);
	NEED(session.sync(s.me, kept.number, false) == 0, 0);
	kaos_node_info before{}, after{};
	NEED(session.stat(s.me, kept.number, before) == 0, 0);
	const fs::Fid late = s.open("/work/late", kReadWrite, KAOS_FS_WALK_CREATE);
	NEED(late, uint64_t(uint32_t(s.last)));
	size_t done = 0;
	NEED(session.sync(s.me, late.number, false) == 0, 0);
	NEED(session.write(s.me, late.number, 0, bytes(std::string("never synced")), done) == 0, 0);
	for (uint32_t round = 0; round < 2; round++) {
		NEED(!s.open("/work/die!"), round);
		// While the server is away, calls and rings say that it is busy.
		until_done([&] {
			std::vector<std::byte> piece(64);
			return session.read(s.me, kept.number, 0, piece, done) == 0 &&
			       session.stat(s.me, kept.number, after) == 0;
		});
		if (round == 0) { // what no sync had seen is gone, and its fid is told so, once
			kaos_node_info lost{};
			NEED(session.stat(s.me, late.number, lost) == 0 && lost.size == 0, lost.size);
			NEED(session.sync(s.me, late.number, false) != 0, 0);
		}
		NEED(read_all(session, kept.number) == data, round);
		NEED(after.size == data.size() && after.data_version == before.data_version, round);
		// A change after the restart: its version is above every one of before the end.
		const std::string mark = "!";
		NEED(session.write(s.me, kept.number, data.size(), bytes(mark), done) == 0, round);
		NEED(session.stat(s.me, kept.number, after) == 0, round);
		NEED(after.data_version >> 32 > before.data_version >> 32, after.data_version);
		NEED(session.sync(s.me, kept.number, false) == 0, round);
		kaos_node_info size{};
		size.size = data.size();
		NEED(session.set_stat(s.me, kept.number, KAOS_FS_SET_SIZE, size) == 0, round);
		NEED(session.sync(s.me, kept.number, false) == 0, round);
		NEED(session.stat(s.me, kept.number, before) == 0, round);
	}
	NEED(text_of(s, "/work/hello") == "hello from the test", 0);
}

// `kfs.driver-death` (LLD-06.4 §8): the disk's driver ends in the middle, and nobody here sees it.
// Only who has the disk itself does (`vfs.dev`, LLD-06.2 §8): its node is another one then.
void kfs_driver_death()
{
	Space s;
	wait_top(s, {"work"});
	const fs::Fid kept = s.open("/work/kept", kReadWrite, KAOS_FS_WALK_CREATE);
	NEED(kept, uint64_t(uint32_t(s.last)));
	Session& session = *s.ns.session(s.me, kept.volume);
	// Which start of the driver a fid of the disk leads to. 0: none, its node is gone.
	const auto start_of = [&](fs::Fid f) {
		uint32_t device_class = 0;
		kaos_handle_t driver = 0;
		if (!f || s.ns.device(s.me, f, KAOS_ACCESS_READ, device_class, driver) != 0) {
			return uint32_t{0};
		}
		const devices::Disk d(driver);
		kaos_block_info info{};
		return d.info(s.me, info) == KAOS_DEV_DONE ? info.start_number : 0;
	};
	const char* const disk = "/dev/disk/fake_block/0/raw";
	fs::Fid raw;
	uint32_t first = 0; // 2: it has ended while the volume was being mounted
	until_done([&] {
		raw = s.open(disk);
		first = start_of(raw);
		return first != 0;
	});
	uint32_t files = 0;
	for (uint32_t n = 0; n < 8 || (first == 1 && start_of(raw) == 1); n++, files++) {
		NEED(n < 60, n); // it does end
		const fs::Fid f =
		    s.open("/work/death-" + std::to_string(n), kReadWrite, KAOS_FS_WALK_CREATE);
		NEED(f, n);
		write_all(session, f.number, kfs_pattern(30'000 + size_t{n % 8} * 17'000, n));
		NEED(session.sync(s.me, f.number, false) == 0, n);
		s.close(f);
	}
	write_all(session, kept.number, kfs_pattern(90'000, 40));
	NEED(session.sync(s.me, kept.number, false) == 0, 0);
	for (uint32_t n = 0; n < files; n++) {
		NEED(text_of(s, "/work/death-" + std::to_string(n)) ==
		         kfs_pattern(30'000 + size_t{n % 8} * 17'000, n),
		     n);
	}
	NEED(read_all(session, kept.number) == kfs_pattern(90'000, 40), 0);
	NEED(first == 2 || start_of(raw) == 0, first); // a node's number is never used again
	until_done([&] { return start_of(s.open(disk)) == 2; });
}

// For the test of the system's end: the volume is in use, with changes that no sync has seen.
void kfs_mounted()
{
	Space s;
	wait_top(s, {"work"});
	const fs::Fid f = s.open("/work/at-the-end", kReadWrite, KAOS_FS_WALK_CREATE);
	NEED(f, uint64_t(uint32_t(s.last)));
	write_all(*s.ns.session(s.me, f.volume), f.number, kfs_pattern(70'000, 7));
}

// `crash.power` (LLD-12.5 §4.6): files are written and synced one after the other, and the
// console is told of each that is safe. It has no end: the harness turns the machine off in
// the middle, and tests/qemu/disks/check-kfs-disk looks for the files that were called safe.
// Each record of 32 bytes names its file and its place, so no block is like another.
void kfs_power()
{
	Space s;
	wait_top(s, {"work"});
	for (uint32_t n = 1;; n++) {
		std::string data(size_t{40'000} + size_t{n} * 4096, 'x');
		for (size_t at = 0; at + 32 <= data.size(); at += 32) {
			char record[40];
			const int size = std::snprintf(record, sizeof record, "power %07u at %09zu\n", n, at);
			data.replace(at, size_t(size), record, size_t(size));
		}
		const std::string name = "/work/power-" + std::to_string(n);
		const fs::Fid f = s.open(name, kReadWrite, KAOS_FS_WALK_CREATE);
		NEED(f, uint64_t(uint32_t(s.last)));
		Session& session = *s.ns.session(s.me, f.volume);
		write_all(session, f.number, data);
		NEED(session.sync(s.me, f.number, false) == 0, n);
		s.close(f);
		Line() << "safe " << uint64_t{n} << " of " << uint64_t{data.size()};
		// And one that nobody promised, for the cut to find half written.
		const fs::Fid g = s.open("/work/unsafe", kReadWrite, KAOS_FS_WALK_CREATE);
		NEED(g, uint64_t(uint32_t(s.last)));
		write_all(session, g.number, kfs_pattern(size_t{300'000}, n));
		s.close(g);
	}
}

// `query.time` (LLD-06.5 §8): the volume has 100,000 files beneath /work/many. The best of some
// attempts counts: the first one brings what it needs from the disk.
void kfs_time()
{
	Space s;
	wait_top(s, {"work"});
	const fs::Fid top = s.open("/work", KAOS_FS_RIGHTS & ~uint32_t{KAOS_FS_APPEND_ONLY});
	NEED(top, uint64_t(uint32_t(s.last)));
	Session& session = *s.ns.session(s.me, top.volume);
	std::vector<std::byte> piece(size_t{32} * 1024);
	const auto best = [&](const char* what, std::string_view text, uint32_t flags, size_t want) {
		uint64_t least = UINT64_MAX, first = 0;
		for (unsigned i = 0; i < 12; i++) {
			const uint64_t start = now();
			fs::Query q;
			NEED(session.query(s.me, top.number, text, flags, 0, q) == 0, i);
			size_t hits = 0;
			for (bool end = false; !end;) {
				size_t done = 0;
				const fs::status_t got = session.query_next(s.me, q.number, piece, done, end);
				NEED(got == 0, uint64_t(uint32_t(got)));
				for (size_t at = 0; at < done; hits++) {
					kaos_fs_dirent d{};
					__builtin_memcpy(&d, piece.data() + at, sizeof d);
					NEED(d.size >= sizeof d + 16 && at + d.size <= done, at);
					at += d.size;
				}
			}
			NEED(session.query_close(s.me, q.number) == 0, 0);
			const uint64_t took = now() - start;
			NEED(hits == want, hits);
			first = i == 0 ? took : first;
			least = std::min(least, took);
		}
		Line() << "query.time " << what << ": best " << least / 1000 << " us, first "
		       << first / 1000 << " us";
		return least;
	};
	const uint64_t one = best("one name", "name == \"file-77777.txt\"", 0, 1);
	const uint64_t part = best("a part", "name == \"*7777*\"", 0, 19);
	const uint64_t none = best("no hit", "name == \"*nowhere*\"", 0, 0);
	NEED(one < 1'000'000, one);
	NEED(part < 100'000'000, part);
	NEED(none < 100'000'000, none);
	s.close(top);
}

// `vfs.boot`: `/system` and `/home` are directories of the volume with the system.
void kfs_root()
{
	Space s;
	std::set<std::string> want{"work", "home"};
	until_done([&] { return top(s).contains("home"); });
	if (top(s).contains("var")) { // QEMU's disk has it, for the log
		want.insert("var");
	}
	wait_top(s, want);
	NEED(text_of(s, "/system/marker") == "the system of the volume", 0);
	NEED(text_of(s, "/home/note") == "a note", 0);
	NEED(volume_of(s, "/system/marker") == volume_of(s, "/work/hello"), 0);
	NEED(!s.open("/system/servers/vfs"), 0); // the boot image's is not seen
	// Above it is `/`, and not the volume's own root.
	NEED(text_of(s, "/system/../work/hello") == "hello from the test", 0);
	NEED(!s.open("/system/../hello"), 0);
	// One file by both of its paths.
	const fs::Fid f = s.open("/system/added", kReadWrite, KAOS_FS_WALK_CREATE);
	NEED(f, uint64_t(uint32_t(s.last)));
	write_all(*s.ns.session(s.me, f.volume), f.number, "by /system");
	s.close(f);
	NEED(text_of(s, "/work/system/added") == "by /system", 0);
}
// No volume is the one with the system: `/system` is the boot image's, and there is no `/home`.
void kfs_root_order()
{
	Space s;
	wait_top(s, {"work", "work 1", "home"});
	NEED(text_of(s, "/system/marker") == "the system of the volume", 0);
}
void kfs_root_lost()
{
	Space s;
	wait_top(s, {"work", "home"});
	NEED(text_of(s, "/system/marker") == "the system of the volume", 0);
	for (uint32_t round = 0; round < 3; round++) {
		until_done([&] { return bool(s.open("/work/hello")); });
		NEED(!s.open("/work/die!"), round);
	}
	wait_top(s, {});
	NEED(!s.open("/system/marker") && s.open("/system/servers/vfs"), 0);
}
void kfs_noroot()
{
	Space s;
	wait_top(s, {"work"});
	NEED(!s.open("/system/marker"), 0);
	NEED(top(s).contains("system") && !top(s).contains("home"), 0);
	const fs::Fid system = s.open("/system");
	NEED(system, 0);
	bool servers = false; // the image's
	for (const auto& [name, type] : s.list(system)) {
		servers = servers || name == "servers";
		NEED(name != "marker", 0);
	}
	NEED(servers, 0);
	NEED(text_of(s, "/work/system/marker") == "the system of the volume", 0);
}

#if !defined(__KAOS__)
// `path.walk` (LLD-10.1 §8): the paths of a confined program. Its mounts are a directory of one
// volume, the root of the other, and a directory further down; nobody serves what is above them.
void path_walk()
{
	using kaos::root::Base;
	Space s;
	wait_top(s, {"one", "one 1"});
	const uint64_t first = volume_of(s, "/one/hello"), second = volume_of(s, "/one 1/hello");
	const auto exported = [&](const char* path) {
		const fs::Fid f = s.open(path, kaos::root::kAllRights);
		NEED(f, uint64_t(uint32_t(s.last)));
		kaos_handle_t badge = 0;
		NEED(s.ns.session(s.me, f.volume)
		             ->export_node(s.me, f.number, kaos::root::kAllRights, badge) == 0,
		     0);
		s.close(f);
		return badge;
	};
	const kaos_handle_t home = exported("/one"), deep = exported("/one/dir/deep"),
	                    apps = exported("/one 1");
	words()[0] = 0; // no flag: the vfs says nothing of what is above
	words()[1] = 79;
	const kaos_sysret r = vfs(KAOS_VFS_SESSION, 2);
	NEED(r.status == KAOS_OK && r.r1 == KAOS_FS_DONE && kaos_meta_recv_caps(r.r2) == 1, r.r1);
	static fs::Namespace own(words()[0]);
	NEED(own.add_mount("/home", uint32_t(first), home) == 0, 0);
	NEED(own.add_mount("/opt/apps/one", uint32_t(second), apps) == 0, 0);
	NEED(own.add_mount("/opt/deep", uint32_t(first), deep) == 0, 0);
	static kaos::root::Paths paths(own);

	// Links to follow: absolute ones mean this program's namespace.
	const auto link = [&](const char* directory, const char* name, const char* target) {
		const fs::Fid d = s.open(directory, kaos::root::kAllRights);
		NEED(d && s.ns.session(s.me, d.volume)->symlink(s.me, d.number, name, target) == 0, 0);
		s.close(d);
	};
	link("/one", "abs", "/opt/deep/file");
	link("/one", "up", "/opt/../home");
	link("/one", "loop", "/home/loop");
	link("/one", "top", "/");
	link("/one/dir/deep", "out", "../../hello"); // above what `deep` is of

	constexpr int32_t kNone = INT32_MIN + 0x6003, kNotDir = INT32_MIN + 0x6005,
	                  kLoops = INT32_MIN + 0x600C, kDenied = INT32_MIN + 2,
	                  kThere = INT32_MIN + 0x6002;
	struct Case {
		const char* from; // where a relative path begins; null: it is absolute
		const char* path;
		uint32_t flags;
		int32_t status;
		const char* is; // its path without links, if it is a directory
	};
	constexpr uint32_t kMake = uint32_t{KAOS_FS_WALK_CREATE} | KAOS_FS_WALK_MAKE_DIR;
	static constexpr Case kCases[] = {
	    {nullptr, "/", 0, 0, "/"},
	    {nullptr, "/..", 0, 0, "/"},
	    {nullptr, "//.//", 0, 0, "/"},
	    {nullptr, "/home", 0, 0, "/home"},
	    {nullptr, "/home/..", 0, 0, "/"},
	    {nullptr, "/home/../home/dir", 0, 0, "/home/dir"},
	    {nullptr, "/home/dir/../../opt", 0, 0, "/opt"},
	    {nullptr, "/opt/apps", 0, 0, "/opt/apps"},
	    {nullptr, "/opt/apps/", 0, 0, "/opt/apps"},
	    {nullptr, "/opt/apps/one", 0, 0, "/opt/apps/one"},
	    {nullptr, "/opt/apps/one/../../..", 0, 0, "/"},
	    {nullptr, "/opt/apps/one/dir/../../../deep", 0, 0, "/opt/deep"},
	    {nullptr, "/./opt//apps/../apps/one/dir/deep", 0, 0, "/opt/apps/one/dir/deep"},
	    {nullptr, "/home/hello", 0, 0, nullptr},
	    {nullptr, "/home/abs", 0, 0, nullptr},
	    {nullptr, "/home/abs", KAOS_FS_WALK_DIRECTORY, kNotDir, nullptr},
	    {nullptr, "/home/abs/", KAOS_FS_WALK_NO_FOLLOW, kNotDir, nullptr},
	    {nullptr, "/home/up/up/dir", 0, 0, "/home/dir"},
	    {nullptr, "/home/top", 0, 0, "/"},
	    {nullptr, "/home/top/opt", 0, 0, "/opt"},
	    {nullptr, "/home/loop", 0, kLoops, nullptr},
	    {nullptr, "/opt/deep/file", 0, 0, nullptr},
	    {nullptr, "/opt/deep/..", 0, 0, "/opt"},
	    {nullptr, "/opt/deep/out", 0, kNone, nullptr}, // `../../hello` is /hello here
	    {nullptr, "/one", 0, kNone, nullptr},
	    {nullptr, "/homes", 0, kNone, nullptr},
	    {nullptr, "/hom", 0, kNone, nullptr},
	    {nullptr, "/opt/nothing/..", 0, kNone, nullptr},
	    {nullptr, "/new", kMake, kDenied, nullptr},
	    {nullptr, "/new/deeper", kMake, kNone, nullptr},
	    {nullptr, "/opt/apps", kMake, kThere, nullptr},
	    {nullptr, "/home/dir", kMake | KAOS_FS_WALK_EXCL, kThere, nullptr},
	    {nullptr, "", 0, kNone, nullptr},
	    {"/", "home/dir", 0, 0, "/home/dir"},
	    {"/", ".", 0, 0, "/"},
	    {"/", "../../opt/..", 0, 0, "/"},
	    {"/opt", "deep", 0, 0, "/opt/deep"},
	    {"/opt/apps", "../../home", 0, 0, "/home"},
	    {"/home", "..", 0, 0, "/"},
	    {"/home/dir", "../..", 0, 0, "/"},
	    {"/home/dir", "../../opt/apps/one/dir", 0, 0, "/opt/apps/one/dir"},
	    {"/home/dir", "deep/../../../home/dir/deep", 0, 0, "/home/dir/deep"},
	    {"/opt/deep", "../..", 0, 0, "/"},
	    {"/opt/deep", "file", 0, 0, nullptr},
	};
	const auto base = [](const kaos::root::Node& n) {
		return Base{.fid = n.fid, .path = n.is_names() ? n.path : nullptr};
	};
	const auto drop = [&](const kaos::root::Node& n) {
		if (n.fid) {
			NEED(own.close(s.me, n.fid) == 0, 0);
		}
	};
	static kaos::root::Node from, found;
	static char text[KAOS_FS_PATH_MAX + 1];
	for (uint64_t i = 0; i < std::size(kCases); i++) {
		const Case& c = kCases[i];
		from = {};
		if (c.from != nullptr) {
			NEED(paths.open(s.me, {}, c.from, 0, 0, from) == 0, i);
		}
		const int32_t st = paths.open(s.me, base(from), c.path, c.flags, 0755, found);
		NEED(st == c.status, i);
		if (st != 0) {
			drop(from);
			continue;
		}
		NEED(found.is_dir() == (c.is != nullptr), i);
		size_t size = 0;
		if (c.is != nullptr) {
			NEED(paths.path_of(s.me, base(found), text, size) == 0 && text == std::string(c.is), i);
			// And as realpath() has it.
			NEED(paths.real(s.me, base(from), c.path, text, size) == 0 && text == std::string(c.is),
			     i);
		}
		drop(found);
		drop(from);
	}
	size_t size = 0;
	NEED(paths.real(s.me, {}, "/home/up/abs", text, size) == 0 &&
	         text == std::string("/opt/deep/file"),
	     0);
	// What a listing of the directories above the mounts has.
	const auto names = [&](const char* directory) {
		std::string all;
		char name[KAOS_FS_NAME_MAX + 1];
		for (uint32_t i = 0; paths.name_in(directory, i, name); i++) {
			all.append(name).append(" ");
		}
		return all;
	};
	NEED(names("/") == "home opt " && names("/opt") == "apps deep " && names("/opt/apps") == "one ",
	     0);
	// A name and its directory.
	char name[KAOS_FS_NAME_MAX + 1];
	bool slash = false;
	NEED(paths.split(s.me, {}, "/home/dir/new//", found, name, slash) == 0 &&
	         name == std::string("new") && slash && found.fid,
	     0);
	drop(found);
	NEED(paths.split(s.me, {}, "/opt/x", found, name, slash) == 0 && !slash && found.is_names(), 0);
	NEED(paths.split(s.me, {}, "///", found, name, slash) == INT32_MIN + 14, 0);
	NEED(paths.split(s.me, {}, "/home/..", found, name, slash) == INT32_MIN + 5, 0);
}
#endif

const Scenario kFileScenarios[] = {
    {"files-serve", serve},
    {"files-rings", rings},
    {"files-rubbish", rubbish},
    {"files-restart", restart},
    {"vfs-files", vfs_files},
    {"vfs-dev", vfs_dev},
    {"vfs-disk", vfs_any_disk},
    {"vfs-mount", vfs_mount},
    {"vfs-ends", vfs_ends},
#if !defined(__KAOS__)
    {"path-walk", path_walk},
#endif
    {"vfs-mounted", vfs_mounted},
    {"vfs-hang", vfs_hang},
    {"loader-hang", loader_hang},
    {"kfs-loader", kfs_loader},
    {"launch-swap", launch_swap},
    {"child-swap", child_swap},
    {"log-files", log_files},
    {"log-early", log_early},
    {"log-restart", log_restart},
    {"log-block", log_block},
    {"log-many", log_many},
    {"crash-files", crash_files},
    {"crash-hang", crash_hang},
    {"crash-vfs", crash_vfs},
#if defined(__KAOS__)
    {"kfs-libraries", kfs_libraries},
    {"child-libraries", child_libraries},
#endif
    {"fine", [] {}},
    {"kfs-files", kfs_files},
    {"kfs-pressure", kfs_pressure},
    {"kfs-storm", kfs_storm},
    {"kfs-restart", kfs_restart},
    {"kfs-driver-death", kfs_driver_death},
    {"kfs-stall", kfs_stall},
    {"kfs-mapped", kfs_mapped},
    {"kfs-mapped-dies", kfs_mapped_dies},
    {"kfs-stall-sync", kfs_stall_sync},
    {"kfs-mounted", kfs_mounted},
    {"kfs-root", kfs_root},
    {"kfs-noroot", kfs_noroot},
    {"kfs-root-order", kfs_root_order},
    {"kfs-root-lost", kfs_root_lost},
    {"kfs-power", kfs_power},
    {"kfs-query", kfs_query},
    {"kfs-time", kfs_time},
    {"kfs-notices", kfs_notices},
    {"kfs-notices-restart", kfs_notices_restart},
    {nullptr, nullptr},
};

} // namespace scenario
