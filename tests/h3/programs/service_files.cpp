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
#include <kaos/fs/session.hpp>
#include <kaos/fsserver/service.hpp>
#include <kaos/service/protocol.h>
#include <random>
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

} // namespace

const Scenario kFileScenarios[] = {
    {"files-serve", serve},     {"files-rings", rings}, {"files-rubbish", rubbish},
    {"files-restart", restart}, {nullptr, nullptr},
};

} // namespace scenario
