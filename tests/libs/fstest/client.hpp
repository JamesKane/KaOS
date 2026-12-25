// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A client of fsserver::Core without a transport: the calls of LLD-06.2 §3.2 as functions.
#pragma once

#include "memvolume.hpp"

#include <kaos/fsserver/core.hpp>
#include <memory>

namespace kaos::test {

using fsserver::Answer;
using fsserver::Core;

inline constexpr uint32_t kAll = KAOS_FS_RIGHTS & ~uint32_t{KAOS_FS_APPEND_ONLY};

// 0, a status_t, or 1000 + the reply's tag for a refusal of the call.
inline int32_t status_of(const Answer& a)
{
	return a.tag == KAOS_FS_DONE    ? 0
	       : a.tag == KAOS_FS_ERROR ? int32_t(a.words[0])
	                                : 1000 + int32_t(a.tag);
}
inline constexpr int32_t kRefused = 1000 + KAOS_FS_NOT_ALLOWED,
                         kBadRequest = 1000 + KAOS_FS_BAD_REQUEST;

struct Walk {
	int32_t status = 0;
	uint32_t result = 0;
	uint64_t word1 = 0;
	kaos_node_info info{};
	std::string text;
	bool created() const { return (word1 & 1) != 0; }
};

// A server: the volume, its state memory, and the library. A volume that can be told to miss
// (MemVolume) is told so here.
template <class V> struct ServerOf {
	V volume;
	std::vector<uint8_t> state = std::vector<uint8_t>(fsserver::kStateBytes);
	std::unique_ptr<Core> core;
	uint64_t missed_after_change = 0;

	template <class... A> explicit ServerOf(A&&... a) : volume(std::forward<A>(a)...) { start(); }
	// A new server over the same volume and state: the old one has died.
	void start()
	{
		if constexpr (requires { volume.restart(); }) {
			volume.restart();
		}
		core = std::make_unique<Core>(volume, state, 5);
		core->adopt();
	}
	Answer ask(const fsserver::Request& r)
	{
		if constexpr (requires { volume.missing; }) {
			for (;;) {
				if (volume.missing) {
					volume.forget();
				}
				for (unsigned round = 0;; round++) {
					const uint32_t before = volume.changes;
					Answer a = core->call(r);
					if (!a.miss) {
						return a;
					}
					missed_after_change += volume.changes != before ? 1 : 0;
					if (round > 200) {
						a.tag = KAOS_FS_IO_ERROR;
						return a;
					}
				}
			}
		} else {
			return core->call(r); // it never misses
		}
	}
	Answer master(uint64_t tag, std::initializer_list<uint64_t> words, uint64_t given = 0)
	{
		const std::vector<uint64_t> w(words);
		return ask({.badge = KAOS_FS_BADGE_MASTER,
		            .tag = tag,
		            .words = w,
		            .text = {},
		            .own_badge = given != 0,
		            .given = given});
	}
	uint64_t session(uint32_t flags = 0, uint64_t koid = 100)
	{
		return master(KAOS_FS_SESSION, {flags, koid}).mint;
	}
	// An export of a directory, as the vfs gets it for a mount.
	uint64_t root(uint32_t rights = kAll, bool floor = false, Ino directory = 0)
	{
		return master(KAOS_FS_ROOT,
		              {rights, floor ? 0u : uint32_t{KAOS_FS_ROOT_NO_FLOOR}, directory})
		    .mint;
	}
};
using Server = ServerOf<MemVolume>;

template <class S> class ClientOf
{
  public:
	using Server = S;
	ClientOf(Server& server, uint64_t badge) : server_(server), badge_(badge) {}
	// With the volume's root as fid 0.
	explicit ClientOf(Server& server, uint32_t rights = kAll, uint32_t flags = 0)
	    : root(server.root(rights)), server_(server), badge_(server.session(flags))
	{
		redeem(root, 0);
	}

	Answer ask(uint64_t tag, std::initializer_list<uint64_t> words, std::string_view text = {},
	           uint64_t given = 0, bool own = true)
	{
		const std::vector<uint64_t> w(words);
		return server_.ask({.badge = badge_,
		                    .tag = tag,
		                    .words = w,
		                    .text = {reinterpret_cast<const uint8_t*>(text.data()), text.size()},
		                    .own_badge = own && given != 0,
		                    .given = given});
	}
	static uint64_t two(uint32_t low, uint32_t high) { return low | uint64_t{high} << 32; }

	Walk walk(uint32_t from, std::string_view path, uint32_t to, uint32_t rights = kAll,
	          uint32_t flags = 0, uint32_t mode = 0644, uint32_t links = 0)
	{
		const Answer a =
		    ask(KAOS_FS_WALK, {two(from, to), two(flags, rights), two(mode, links)}, path);
		Walk w;
		w.status = status_of(a);
		if (w.status == 0) {
			w.result = uint32_t(a.words[0]);
			w.word1 = a.words[1];
			size_t at = 0;
			if (w.result == KAOS_FS_WALKED_DONE) {
				std::memcpy(&w.info, a.bytes.data(), sizeof w.info);
				at = sizeof w.info;
			}
			w.text.assign(a.bytes.begin() + ptrdiff_t(at), a.bytes.end());
		}
		return w;
	}
	int32_t close(uint32_t fid) { return status_of(ask(KAOS_FS_CLOSE, {1, fid})); }
	int32_t map(uint32_t fid, uint32_t rights)
	{
		return status_of(ask(KAOS_FS_MAP, {two(fid, rights), 0}));
	}
	int32_t dup(uint32_t fid, uint32_t to, uint32_t rights)
	{
		return status_of(ask(KAOS_FS_DUP, {two(fid, to), rights}));
	}
	int32_t stat(uint32_t fid, kaos_node_info& out)
	{
		const Answer a = ask(KAOS_FS_STAT, {fid});
		if (a.tag == KAOS_FS_DONE) {
			std::memcpy(&out, a.bytes.data(), sizeof out);
		}
		return status_of(a);
	}
	int32_t resize(uint32_t fid, uint64_t size)
	{
		return status_of(ask(KAOS_FS_SET_STAT, {two(fid, KAOS_FS_SET_SIZE), 0, 0, size}));
	}
	int32_t preallocate(uint32_t fid, uint64_t offset, uint64_t length)
	{
		return status_of(ask(KAOS_FS_PREALLOCATE, {fid, offset, length}));
	}
	int32_t symlink(uint32_t dir, std::string_view name, std::string_view target)
	{
		return status_of(
		    ask(KAOS_FS_SYMLINK, {dir, name.size()}, std::string(name) + std::string(target)));
	}
	int32_t link(uint32_t fid, uint32_t dir, std::string_view name)
	{
		return status_of(ask(KAOS_FS_LINK, {two(fid, dir)}, name));
	}
	int32_t rename(uint32_t from, std::string_view old_name, uint32_t to, std::string_view new_name,
	               uint32_t flags = 0)
	{
		return status_of(ask(KAOS_FS_RENAME_CALL,
		                     {two(from, to), two(uint32_t(old_name.size()), flags)},
		                     std::string(old_name) + std::string(new_name)));
	}
	int32_t remove(uint32_t dir, std::string_view name, uint32_t flags = 0, Ino ino = 0)
	{
		return status_of(ask(KAOS_FS_REMOVE, {two(dir, flags), ino}, name));
	}
	// 0: it failed; status() says how.
	uint64_t export_node(uint32_t fid, uint32_t rights)
	{
		const Answer a = ask(KAOS_FS_EXPORT_CALL, {two(fid, rights), 0});
		last = status_of(a);
		return a.mint;
	}
	uint64_t export_entry(uint32_t dir, std::string_view name, uint32_t rights)
	{
		const Answer a = ask(KAOS_FS_EXPORT_CALL, {two(dir, rights), KAOS_FS_EXPORT_ENTRY}, name);
		last = status_of(a);
		return a.mint;
	}
	int32_t redeem(uint64_t badge, uint32_t to, uint32_t rights = 0, bool own = true,
	               bool make = false, kaos_node_info* info = nullptr)
	{
		const Answer a =
		    ask(KAOS_FS_REDEEM, {two(to, rights), make ? two(1, 0644) : 0}, {}, badge, own);
		if (a.tag == KAOS_FS_DONE && info != nullptr) {
			std::memcpy(info, a.bytes.data(), sizeof *info);
		}
		return status_of(a);
	}
	int32_t lock(uint32_t fid, uint32_t op, bool wait = false, bool* waits = nullptr)
	{
		const Answer a =
		    ask(KAOS_FS_LOCK, {two(fid, op), wait ? 0u : uint32_t{KAOS_FS_LOCK_NO_WAIT}});
		if (waits != nullptr) {
			*waits = a.wait;
		}
		return status_of(a);
	}

	// The ring's requests, with areas of 64 KiB each.
	kaos_fs_completion ring(uint16_t op, uint32_t fid, uint64_t offset, uint32_t length,
	                        uint16_t flags = 0)
	{
		const kaos_fs_request q{.tag = ++tags_,
		                        .op = op,
		                        .flags = flags,
		                        .fid = fid,
		                        .offset = offset,
		                        .length = length,
		                        .area = 0,
		                        .name = 0,
		                        .name_length = 0,
		                        .reserved = {}};
		return ring(q);
	}
	kaos_fs_completion ring(const kaos_fs_request& q)
	{
		if constexpr (requires { server_.volume.missing; }) {
			for (;;) {
				if (server_.volume.missing) {
					server_.volume.forget();
				}
				for (;;) {
					const uint32_t before = server_.volume.changes;
					const fsserver::Done d = server_.core->ring(badge_, q, mine, theirs);
					if (!d.miss) {
						return d.completion;
					}
					server_.missed_after_change += server_.volume.changes != before ? 1 : 0;
				}
			}
		} else {
			return server_.core->ring(badge_, q, mine, theirs).completion;
		}
	}
	int32_t write(uint32_t fid, uint64_t offset, std::string_view data, uint32_t* count = nullptr)
	{
		std::memcpy(mine.data(), data.data(), data.size());
		const kaos_fs_completion c = ring(KAOS_FS_OP_WRITE, fid, offset, uint32_t(data.size()));
		if (count != nullptr) {
			*count = c.count;
		}
		return c.status;
	}
	int32_t append(uint32_t fid, std::string_view data, uint64_t* end = nullptr)
	{
		std::memcpy(mine.data(), data.data(), data.size());
		const kaos_fs_completion c = ring(KAOS_FS_OP_APPEND, fid, 0, uint32_t(data.size()));
		if (end != nullptr) {
			*end = c.value;
		}
		return c.status;
	}
	int32_t read(uint32_t fid, uint64_t offset, uint32_t length, std::string& out)
	{
		const kaos_fs_completion c = ring(KAOS_FS_OP_READ, fid, offset, length);
		out.assign(reinterpret_cast<const char*>(theirs.data()), c.status == 0 ? c.count : 0);
		return c.status;
	}
	// Every name of a directory, in the order told, with `room` bytes for each request.
	// `f` for each name, after the piece that told it has come: it may change the directory.
	template <class F> int32_t list_each(uint32_t fid, uint32_t room, F f)
	{
		for (uint64_t cookie = 0;;) {
			const kaos_fs_completion c = ring(KAOS_FS_OP_READDIR, fid, cookie, room);
			if (c.status != 0) {
				return c.status;
			}
			std::vector<std::string> piece;
			for (uint32_t at = 0; at < c.count;) {
				kaos_fs_dirent e{};
				std::memcpy(&e, theirs.data() + at, sizeof e);
				piece.emplace_back(reinterpret_cast<const char*>(theirs.data()) + at + sizeof e,
				                   e.name_length);
				at += e.size;
			}
			for (const std::string& n : piece) {
				f(n);
			}
			if (c.value == 0) {
				return 0;
			}
			cookie = c.value;
		}
	}
	int32_t list(uint32_t fid, std::vector<std::string>& names, uint32_t room = 4096)
	{
		names.clear();
		return list_each(fid, room, [&](const std::string& n) { names.push_back(n); });
	}
	int32_t sync(uint32_t fid) { return ring(KAOS_FS_OP_SYNC, fid, 0, 0).status; }

	uint64_t badge() const { return badge_; }
	uint64_t root = 0; // the export that fid 0 came from
	int32_t last = 0;
	std::vector<uint8_t> mine = std::vector<uint8_t>(KAOS_FS_AREA),
	                     theirs = std::vector<uint8_t>(KAOS_FS_AREA);

  private:
	Server& server_;
	uint64_t badge_;
	uint64_t tags_ = 0;
};
using Client = ClientOf<Server>;

} // namespace kaos::test
