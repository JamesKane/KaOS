// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// One team's session with one file system server (LLD-06.2 §5.1): the calls of §3.2 as
// functions, and ring pairs for reading and writing. No libroot, no libbe, no heap. Every function
// answers a status_t. Any thread may use it: a request has a pair for itself until it ends, and a
// thread waits only if all are taken.
// The server is not trusted with this program's memory: what it says of lengths is checked.
#pragma once

#include <kaos/caller.hpp>
#include <kaos/fs/notices.hpp>
#include <kaos/fs/protocol.h>
#include <kaos/ring/user_world.hpp>
#include <kaos/service/lock.hpp>
#include <kaos/service/shared.hpp>
#include <optional>
#include <span>
#include <string_view>

namespace kaos::fs {

using status_t = int32_t;

struct Walked {
	uint32_t result = 0; // KAOS_FS_WALKED_*
	bool created = false, parent = false;
	uint64_t mount = 0; // MOUNT: its id
	uint32_t links = 0; // LINK: how many were followed
	kaos_node_info info{};
	uint32_t text_size = 0;
	char text[KAOS_FS_PATH_MAX + 1]{}; // what is left, or the name; with a NUL
	std::string_view rest() const { return {text, text_size}; }
};

struct Described {
	bool entry = false, floor = false;
	uint32_t rights = 0;
	uint64_t ino = 0, directory = 0;
	uint32_t name_size = 0;
	char name[KAOS_FS_NAME_MAX + 1]{};
};

struct IndexInfo {
	uint32_t type = 0, state = 0; // state: 0 ready, 1 being built, 2 being removed
	uint64_t entries = 0;
	uint32_t built = 0; // in thousandths
	uint32_t name_size = 0;
	char name[KAOS_FS_NAME_MAX + 1]{};
};
struct Query { // LLD-06.5 §3.2
	uint64_t number = 0;
	bool scan = false;             // it walks all nodes
	uint32_t fault = 0, place = 0; // of B_BAD_VALUE: what is wrong in the text, and where
};

// A ring of notices and its bell (LLD-06.6 §3.1): a session's with a server, or a team's with
// the vfs for the volumes. One reader.
class NoticePort
{
  public:
	NoticePort() = default;
	~NoticePort() { close(); }
	NoticePort(const NoticePort&) = delete;
	NoticePort& operator=(const NoticePort&) = delete;
	// `tag`: KAOS_FS_NOTICES at a session's badge, KAOS_VFS_NOTICES at the vfs. A ring that was
	// is ended first.
	status_t open(const Caller& me, kaos_handle_t to, uint64_t tag, uint64_t until = 0);
	void close();
	bool is_open() const { return reader_.attached(); }
	NoticeReader::Got next(Notice& out) { return reader_.next(out); }
	// Until a notice is there, or `until` (0: for ever). kTimedOut; kBusy: the server has
	// ended, and the ring is to be opened again; kIoError: it is not open.
	status_t wait(uint64_t until);
	// For a reader that waits for several ports with a wait set of its own. signal(): raised
	// (bit 1) when a notice may be there. bell(): its peer has gone when the server has ended.
	// prepare_wait(): false if a notice is there already; end_wait() after the wait, or
	// instead of it.
	kaos_handle_t signal() const { return signal_; }
	kaos_handle_t bell() const { return bell_; }
	bool prepare_wait() { return reader_.prepare_wait(); }
	void end_wait() { reader_.end_wait(); }

  private:
	kaos_handle_t signal_ = 0, bell_ = 0, set_ = 0;
	service::Mapped mine_, theirs_;
	NoticeReader reader_;
};

class Session
{
  public:
	explicit Session(kaos_handle_t badge = 0) : badge_(badge) {} // it is the session's to close
	~Session() { close_all(); }
	Session(const Session&) = delete;
	Session& operator=(const Session&) = delete;
	void adopt(kaos_handle_t badge);
	void close_all();
	kaos_handle_t badge() const { return badge_; }

	status_t probe(const Caller& me, uint32_t& volume);
	status_t walk(const Caller& me, uint32_t from, std::string_view path, uint32_t to,
	              uint32_t rights, uint32_t flags, uint32_t mode, uint32_t links, Walked& out);
	status_t dup(const Caller& me, uint32_t fid, uint32_t to, uint32_t rights);
	status_t close(const Caller& me, uint32_t fid);
	status_t stat(const Caller& me, uint32_t fid, kaos_node_info& out);
	status_t set_stat(const Caller& me, uint32_t fid, uint32_t mask, const kaos_node_info& with);
	status_t preallocate(const Caller& me, uint32_t fid, uint64_t offset, uint64_t length);
	status_t symlink(const Caller& me, uint32_t dir, std::string_view name,
	                 std::string_view target);
	status_t link(const Caller& me, uint32_t fid, uint32_t dir, std::string_view name);
	status_t rename(const Caller& me, uint32_t from, std::string_view old_name, uint32_t to,
	                std::string_view new_name, uint32_t flags);
	status_t remove(const Caller& me, uint32_t dir, std::string_view name, uint32_t flags,
	                uint64_t ino);
	status_t read_link(const Caller& me, uint32_t fid, std::span<char> to, size_t& size);
	// A badge that is the caller's to close.
	status_t export_node(const Caller& me, uint32_t fid, uint32_t rights, kaos_handle_t& badge);
	status_t export_entry(const Caller& me, uint32_t dir, std::string_view name, uint32_t rights,
	                      kaos_handle_t& badge);
	// The badge stays the caller's.
	status_t redeem(const Caller& me, kaos_handle_t badge, uint32_t to, uint32_t rights, bool make,
	                kaos_node_info* info);
	status_t describe(const Caller& me, kaos_handle_t badge, Described& out);
	status_t path(const Caller& me, uint32_t fid, std::span<char> to, size_t& size, bool& cut);
	status_t lock(const Caller& me, uint32_t fid, uint32_t op, bool wait);
	// LLD-06.8 §4.7: the memory that has `offset`, for KAOS_FS_READ and, if asked for,
	// KAOS_FS_WRITE. It is the caller's to map and to close; `first` and `bytes` say which part
	// of the file it is.
	status_t map(const Caller& me, uint32_t fid, uint32_t rights, uint64_t offset, uint64_t& first,
	             uint64_t& bytes, kaos_handle_t& memory);
	status_t info(const Caller& me, kaos_fs_info& out);
	status_t by_id(const Caller& me, uint64_t ino, uint32_t to, uint32_t rights);
	status_t attr_info(const Caller& me, uint32_t fid, std::string_view name, uint32_t& type,
	                   uint64_t& size);
	status_t attr_remove(const Caller& me, uint32_t fid, std::string_view name);
	status_t attr_rename(const Caller& me, uint32_t fid, std::string_view from,
	                     std::string_view to);
	// 0 in `next` at the end.
	status_t attr_list(const Caller& me, uint32_t fid, uint64_t cookie, uint64_t& next,
	                   std::span<char> name, size_t& name_size, uint32_t& type, uint64_t& size);

	// Indexes and queries (LLD-06.5). `fid`: one with MANAGE.
	status_t index_create(const Caller& me, uint32_t fid, std::string_view name, uint32_t type);
	status_t index_remove(const Caller& me, uint32_t fid, std::string_view name);
	// 0 in `next` at the end.
	status_t index_list(const Caller& me, uint64_t cookie, uint64_t& next, IndexInfo& out);
	// TEND (LLD-06.4 §4.12), `op`: KAOS_FS_TEND_*; `fid`: one with MANAGE. `bad`: the bad blocks
	// of files from the number `from` on; `count`: how many came.
	status_t tend(const Caller& me, uint32_t op, uint32_t fid, uint64_t from,
	              std::span<kaos_fs_bad> bad, size_t& count, kaos_fs_tend& out);
	// `fid`: a directory with QUERY; what is beneath it is asked. `flags`: KAOS_FS_QUERY_*.
	status_t query(const Caller& me, uint32_t fid, std::string_view text, uint32_t flags,
	               uint64_t cookie, Query& out);
	// Whole records: a kaos_fs_dirent with its name, then the directory's number and the token,
	// 8 bytes each. `to` holds one record at least if it has 304 bytes.
	status_t query_next(const Caller& me, uint64_t number, std::span<std::byte> to, size_t& done,
	                    bool& end);
	status_t query_close(const Caller& me, uint64_t number);
	// A fid for what the query returned, with the rights of the query's fid at most.
	status_t redeem_token(const Caller& me, uint64_t number, uint64_t ino, uint64_t token,
	                      uint32_t to, uint32_t rights, kaos_node_info* info);

	// Notices (LLD-06.6). A session has one ring of them, for one reader. open_notices() makes
	// it, and makes it anew after the server was started again: the watches and live queries
	// that were are no more then.
	status_t open_notices(const Caller& me);
	NoticePort& notices() { return notes_; }
	status_t watch(const Caller& me, uint32_t fid, uint32_t flags, uint64_t cookie);
	status_t unwatch(const Caller& me, uint64_t cookie, uint64_t ino, uint64_t& ended);

	// A call of a server's own (the vfs's DEVICE): the words are in me.words, before and after.
	// `count` words came, and behind them `got` handles, which are the caller's to close.
	status_t raw(const Caller& me, uint64_t tag, uint32_t words, uint32_t caps, uint32_t& count,
	             uint32_t& got)
	{
		return call(me, tag, words, caps, count, got);
	}

	// By the ring. As many bytes as one request can carry are done at a time; `done` says how
	// many it were.
	status_t read(const Caller& me, uint32_t fid, uint64_t offset, std::span<std::byte> to,
	              size_t& done);
	status_t write(const Caller& me, uint32_t fid, uint64_t offset, std::span<const std::byte> from,
	               size_t& done);
	status_t append(const Caller& me, uint32_t fid, std::span<const std::byte> from, uint64_t& end);
	status_t sync(const Caller& me, uint32_t fid, bool data_only);
	// Whole kaos_fs_dirent records; `next` is the cookie to go on with, 0 at the end.
	status_t read_dir(const Caller& me, uint32_t fid, uint64_t cookie, std::span<std::byte> to,
	                  size_t& done, uint64_t& next);
	status_t attr_read(const Caller& me, uint32_t fid, std::string_view name, uint64_t offset,
	                   std::span<std::byte> to, size_t& done, uint32_t& type, uint64_t& size);
	status_t attr_write(const Caller& me, uint32_t fid, std::string_view name, uint32_t type,
	                    uint64_t offset, std::span<const std::byte> from, bool truncate);

	// How long a call or a request may take, in ns; 0: for ever. After B_TIMED_OUT the rings are
	// closed: what became of the request is not known.
	uint64_t patience = 0;
	// The rings are opened again by the next request.
	void reset_rings()
	{
		for (Pair& p : pairs_) {
			const service::Hold hold(p.lock);
			end_rings(p);
		}
	}
	// For tests: the region of the pair that a lone thread reads and writes by, to write rubbish
	// into; and how many pairs are open.
	std::span<std::byte> own_region() const { return {pairs_[1].mine.at, pairs_[1].mine.size}; }
	kaos_handle_t own_memory() const { return pairs_[1].mine.memory; }
	uint32_t open_pairs() const
	{
		uint32_t n = 0;
		for (const Pair& p : pairs_) {
			n += p.in ? 1 : 0;
		}
		return n;
	}

  private:
	using In = ring::Consumer<ring::UserWorld>;
	using Out = ring::Producer<ring::UserWorld>;

	// Pair 0 is for the calls whose text does not fit in a message. Of the others the last is the
	// only one that a SYNC takes: it can last long.
	struct Pair {
		service::Lock lock; // over the rest, while a request is on its way
		kaos_handle_t signal = 0, set = 0, bell = 0, ringer = 0;
		service::Mapped mine, theirs;
		std::optional<Out> out;
		std::optional<In> in;
		uint32_t depth = 0;
		uint64_t area = 0; // bytes of each side's
		uint64_t tags = 0;
		uint32_t ends = 0; // server_ends() when its server was last known to live
		bool gone = false;
		std::byte* client_area() const { return mine.at + kaos_fs_client_area(depth); }
		const std::byte* server_area() const { return theirs.at + kaos_fs_server_area(depth); }
	};
	// A pair for one request, and its lock.
	class Taken;

	status_t call(const Caller& me, uint64_t tag, uint32_t words, uint32_t caps, uint32_t& count,
	              uint32_t& got);
	// Words 0 to 3 are set; the text goes inline, or by the area if it is long.
	status_t call_text(const Caller& me, uint64_t tag, std::string_view a, std::string_view b,
	                   uint32_t caps, uint32_t& count, uint32_t& got,
	                   size_t most = KAOS_FS_PATH_MAX + KAOS_FS_NAME_MAX);
	status_t open_rings(const Caller& me, Pair& p, uint64_t area = KAOS_FS_AREA);
	static void end_rings(Pair& p);
	status_t ring(const Caller& me, Pair& p, kaos_fs_request& q, kaos_fs_completion& out);
	void count_moved(const Pair& p, uint64_t bytes);

	kaos_handle_t badge_ = 0;
	NoticePort notes_;
	Pair pairs_[KAOS_FS_PAIRS];
	uint64_t moved_ = 0; // by requests that filled an area
	uint32_t turns_ = 0; // whose turn it is to be waited for
};

// A reply's tag as a status_t; `word` is word 0 of an ERROR.
status_t status_of_reply(uint64_t tag, uint64_t word);

// How often this program saw that a server had ended under a call or a request of its own. B_BUSY
// with a higher number than before the call means that, and what only asks may be repeated; with
// the same number it is the server's answer.
uint32_t server_ends();

} // namespace kaos::fs
