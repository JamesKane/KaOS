// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The file protocol between teams (LLD-06.2 §8): a server over a file system in memory, with the
// library's transport, and clients with the library's session. The client stands in for the vfs:
// it keeps the server's state memory and has the master badge.
#include "memvolume.hpp"
#include "service_devices.hpp"

#include <atomic>
#include <kaos/abi/ipc.h>
#include <kaos/bootfs/bootfs.hpp>
#include <kaos/deviceclient/disk.hpp>
#include <kaos/fs/namespace.hpp>
#include <kaos/fs/session.hpp>
#include <kaos/fsserver/service.hpp>
#include <kaos/service/protocol.h>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace scenario {

using namespace kaos;
using fs::Session;

namespace {

// What the server answers to a badge of `init`'s.
enum : uint64_t { kState = 200, kMaster = 201, kDie = 202 };
constexpr size_t kStatePages = (fsserver::kStateBytes + 4095) / 4096;
constexpr uint32_t kAll = KAOS_FS_RIGHTS & ~uint32_t{KAOS_FS_APPEND_ONLY};
constexpr size_t kLong = 100'000;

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
	}
	return true;
}

// The same tree at every start, with the same numbers.
void serve()
{
	test::MemVolume volume;
	volume.capacity = uint64_t{64} << 20; // a request may ask for anything
	(void)volume.make("dir/a", KAOS_MODE_FILE | 0644, pattern(kLong));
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

// A team has one namespace: its session with a volume is one, and so are its fid numbers.
fs::Namespace& the_namespace()
{
	static fs::Namespace ns(self().startup.slot(KAOS_SLOT_VFS));
	static bool loaded;
	if (!loaded) {
		const fs::status_t r = ns.load(service::me());
		NEED(r == 0, uint64_t(uint32_t(r)));
		loaded = true;
	}
	return ns;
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

	// Unmount under use: not without "even if". With it the volume goes, and only that one.
	const PartRecord gone = parts[0].volume == first ? parts[0] : parts[1];
	const fs::Fid held = s.open("/one/hello");
	NEED(held, 0);
	words()[0] = first;
	words()[1] = 0;
	kaos_sysret r = vfs(KAOS_VFS_UNMOUNT, 2);
	NEED(r.status == KAOS_OK && r.r1 == KAOS_FS_BUSY, r.r1);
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

void vfs_dev()
{
	vfs_disk(true);
}
void vfs_any_disk()
{
	vfs_disk(false);
}

} // namespace

const Scenario kFileScenarios[] = {
    {"files-serve", serve},       {"files-rings", rings},   {"files-rubbish", rubbish},
    {"files-restart", restart},   {"vfs-files", vfs_files}, {"vfs-dev", vfs_dev},
    {"vfs-disk", vfs_any_disk},   {"vfs-mount", vfs_mount}, {"vfs-ends", vfs_ends},
    {"vfs-mounted", vfs_mounted}, {"vfs-hang", vfs_hang},   {nullptr, nullptr},
};

} // namespace scenario
