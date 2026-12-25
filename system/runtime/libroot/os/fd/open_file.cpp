// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "open_file.hpp"

#include "../signal/signal.hpp"
#include "pipe.hpp"
#include "table.hpp"
#include "terminal.hpp"

#include <kaos/logclient/logclient.hpp>
#include <kaos/logclient/protocol.h>
#include <kaos/service/shared.hpp>
#include <limits.h>
#include <new>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <unistd.h>

// For the file protocol's client, which maps its rings.
kaos_handle_t kaos::service::own_domain()
{
	return kaos::root::g_team.domain;
}

namespace kaos::root {

namespace {

constexpr size_t kLogMax = 4096; // KAOS_LOG_WRITE_MAX
constexpr uint32_t kOpenMax = 4096;
constexpr uint32_t kStatusFlags = O_APPEND | O_NONBLOCK | O_SYNC | O_DSYNC;

using Table = FdTable<OpenFile, Lock, Hold, kOpenMax>;
constinit Table g_table;

Table::Chunk* more_entries()
{
	return static_cast<Table::Chunk*>(calloc(1, sizeof(Table::Chunk)));
}

// The team's one namespace (LLD-06.2 §5.1). It is made at the start and never destroyed: libbe
// finds it here, and threads may still use it when the program ends.
alignas(fs::Namespace) constinit char g_room[sizeof(fs::Namespace)]{};
constinit fs::Namespace* g_names = nullptr;
constinit Lock g_load_lock;
constinit bool g_loaded = false;

constinit Lock g_place_lock; // over the working directory's pointer
constinit OpenFile* g_place = nullptr;
constinit unsigned g_umask = 022;

int from_table(int r)
{
	return r >= 0 ? r : r == kTooManyFds ? EMFILE : r == kNoMemoryForFds ? ENOMEM : EBADF;
}

int file_of(Found& found, Kind kind, Ref& out)
{
	Ref file(new_file(kind));
	if (!file) {
		return ENOMEM;
	}
	if (kind == Kind::Names) {
		file->path = strdup(found->path);
		if (file->path == nullptr) {
			return ENOMEM;
		}
	}
	file->fid = found->fid;
	found->fid = {};
	out = static_cast<Ref&&>(file);
	return 0;
}

Kind kind_of(const Found& found)
{
	switch (found.node.type()) {
	case KAOS_MODE_DIR:
		return found.node.is_names() ? Kind::Names : Kind::Directory;
	case KAOS_MODE_DEVICE:
		return Kind::Device;
	default:
		return Kind::File;
	}
}

Ref working_directory()
{
	{
		const Hold hold(g_place_lock);
		if (g_place != nullptr) {
			Table::take(*g_place);
			return Ref(g_place);
		}
	}
	// The first use: the block has a path.
	const char* const path = g_team.startup.string(g_team.startup.header().cwd_path);
	Found found;
	Ref file;
	if (find(AT_FDCWD, path != nullptr && *path == '/' ? path : "/", KAOS_FS_WALK_DIRECTORY, 0,
	         found) != 0 ||
	    file_of(found, kind_of(found), file) != 0) {
		return Ref();
	}
	const Hold hold(g_place_lock);
	if (g_place == nullptr) {
		g_place = file.take();
	}
	Table::take(*g_place);
	return Ref(g_place);
}

// Is it `/dev/null` as it is written? A program that may not have devices does not get to see /dev.
bool says_null(const char* path)
{
	if (*path != '/') {
		return false;
	}
	const char* const want[] = {"dev", "null"};
	size_t have = 0;
	while (*path != 0) {
		path += strspn(path, "/");
		const size_t n = strcspn(path, "/");
		if (n == 0 || (n == 1 && *path == '.')) {
			path += n;
			continue;
		}
		if (have == 2 || n != strlen(want[have]) || memcmp(path, want[have], n) != 0) {
			return false;
		}
		have++;
		path += n;
	}
	return have == 2;
}

// `/dev/null` is libroot's own (§4.5): asked only when no server has the path.
bool is_null(const Place& at, const char* path)
{
	if (says_null(path)) {
		return true;
	}
	Found directory;
	char name[KAOS_FS_NAME_MAX + 1], whole[16];
	bool slash = false;
	size_t size = 0;
	return find_parent(at, path, directory, name, slash) == 0 && strcmp(name, "null") == 0 &&
	       !slash && directory->fid.volume == KAOS_VOLUME_DEV &&
	       Paths(*names()).path_of(me(), directory.base(), whole, size) == 0 &&
	       strcmp(whole, "/dev") == 0;
}

bool ends_in_null(const char* path)
{
	const size_t n = strlen(path);
	return n >= 4 && strcmp(path + n - 4, "null") == 0;
}

} // namespace

// ---- The file system ----------------------------------------------------------------------------

kaos::Caller me()
{
	return {.words = static_cast<uint64_t*>(kaos_this_tcb()->msg_page), .support = g_team.support};
}

fs::Namespace* names()
{
	if (__atomic_load_n(&g_loaded, __ATOMIC_ACQUIRE)) {
		return g_names;
	}
	const Hold hold(g_load_lock);
	if (!g_loaded) {
		// A service has no mounts in its block: the vfs says what its namespace is.
		if (g_team.startup.slot(KAOS_SLOT_VFS) == 0 || g_names->load(me()) != 0) {
			return nullptr;
		}
		__atomic_store_n(&g_loaded, true, __ATOMIC_RELEASE);
	}
	return g_names;
}

fs::Session* session_of(fs::Fid fid)
{
	fs::Namespace* const ns = names();
	return ns != nullptr ? ns->session(me(), fid.volume) : nullptr;
}

int to_errno(fs::status_t s)
{
	if (s == fs::status_t{EPERM}) {
		return EACCES;
	}
	return s == 0 || kaos_root_error_name(s) != nullptr ? s : EIO;
}

bool wait_for_server(uint32_t tries)
{
	constexpr uint32_t kTries = 200; // 10 s
	if (tries >= kTries) {
		return false;
	}
	sleep_until(monotonic_ns() + 50'000'000);
	return true;
}

int close_fid(fs::Fid fid)
{
	const Critical whole;
	return to_errno(asked([&] { return names()->close(me(), fid); }));
}

Found::~Found()
{
	if (node.fid) {
		(void)close_fid(node.fid);
	}
}

// ---- Descriptors --------------------------------------------------------------------------------

OpenFile* new_file(Kind kind)
{
	void* const at = calloc(1, sizeof(OpenFile));
	if (at == nullptr) {
		return nullptr;
	}
	auto* const file = new (at) OpenFile;
	file->kind = kind;
	return file;
}

int release(OpenFile* file)
{
	if (!Table::drop(*file)) {
		return 0;
	}
	const Critical whole;
	const int r = file->fid && close_fid(file->fid) == EIO ? EIO : 0;
	if (file->pipe != nullptr) {
		PipeEnd::close(file->pipe);
	}
	if (file->terminal != nullptr) {
		Terminal::close(file->terminal);
	}
	free(file->path);
	free(file);
	return r;
}

Ref another(OpenFile& file)
{
	Table::take(file);
	return Ref(&file);
}

Ref fd_get(int fd)
{
	return Ref(g_table.find(fd));
}

int fd_install(Ref& file, uint32_t flags, int lowest)
{
	const int fd = g_table.add(&*file, flags, static_cast<uint32_t>(lowest), more_entries);
	if (fd >= 0) {
		(void)file.take();
	}
	return from_table(fd);
}

int fd_put(int fd, Ref& file, uint32_t flags)
{
	OpenFile* was = nullptr;
	const int r = g_table.put(fd, &*file, flags, was, more_entries);
	if (r >= 0) {
		(void)file.take();
	}
	const Ref old(was);
	return from_table(r);
}

int next_fd(int from, Ref& file, uint32_t& flags)
{
	OpenFile* found = nullptr;
	const int fd = g_table.next(from, found, flags);
	if (fd >= 0) {
		file = Ref(found);
	}
	return fd;
}

// ---- Paths --------------------------------------------------------------------------------------

int base_of(const Place& at, const char* path, Ref& out)
{
	if (path == nullptr) {
		return EFAULT;
	}
	if (*path == '/') {
		return 0;
	}
	out = at.directory != nullptr ? another(*at.directory)
	      : at.at == AT_FDCWD     ? working_directory()
	                              : fd_get(at.at);
	if (!out) {
		return at.at == AT_FDCWD ? ENOENT : EBADF;
	}
	return out->kind == Kind::Directory || out->kind == Kind::Names ? 0 : ENOTDIR;
}

int find(const Place& at, const char* path, uint32_t flags, unsigned mode, Found& out)
{
	const Critical whole;
	Ref base;
	if (const int r = base_of(at, path, base); r != 0) {
		return r;
	}
	fs::Namespace* const ns = names();
	if (ns == nullptr) {
		return ENOENT;
	}
	Paths paths(*ns);
	const auto walk = [&] {
		return paths.open(me(), base ? base->base() : Base{}, path, flags, mode, out.node);
	};
	const fs::status_t s = (flags & KAOS_FS_WALK_EXCL) != 0 ? done_once(walk) : asked(walk);
	if (s != 0) {
		out.node.fid = {};
		if (ends_in_null(path) && is_null(at, path)) {
			out.node = {};
			out.node.info.mode = KAOS_MODE_DEVICE | 0666;
			out.node.info.links = 1;
			out.node.info.io_size = kPage;
			out.node.info.rights = KAOS_FS_READ | KAOS_FS_WRITE;
			out.node.info.volume = KAOS_VOLUME_DEV;
			out.null = true;
			return (flags & KAOS_FS_WALK_EXCL) != 0        ? EEXIST
			       : (flags & KAOS_FS_WALK_DIRECTORY) != 0 ? ENOTDIR
			                                               : 0;
		}
	}
	return to_errno(s);
}

int find_parent(const Place& at, const char* path, Found& out, char (&name)[KAOS_FS_NAME_MAX + 1],
                bool& slash)
{
	const Critical whole;
	Ref base;
	if (const int r = base_of(at, path, base); r != 0) {
		return r;
	}
	fs::Namespace* const ns = names();
	if (ns == nullptr) {
		return ENOENT;
	}
	Paths paths(*ns);
	return to_errno(asked([&] {
		return paths.split(me(), base ? base->base() : Base{}, path, out.node, name, slash);
	}));
}

int open_file(const Place& at, const char* path, int flags, unsigned mode, Ref& out)
{
	const int access = flags & O_ACCMODE;
	const bool create = (flags & O_CREAT) != 0;
	const bool no_follow = (flags & O_NOFOLLOW) != 0;
	const bool read = access != O_WRONLY && (flags & O_EXEC) == 0, write = access != O_RDONLY;
	if (access == O_ACCMODE || (create && (flags & O_DIRECTORY) != 0)) {
		return EINVAL;
	}
	if (path == nullptr) {
		return EFAULT;
	}
	const size_t size = strlen(path);
	if (create && size > 1 && path[size - 1] == '/') {
		return EISDIR;
	}
	const bool truncate = (flags & O_TRUNC) != 0 && write;
	uint32_t walk = (flags & O_DIRECTORY) != 0 ? KAOS_FS_WALK_DIRECTORY : 0;
	walk |= no_follow ? KAOS_FS_WALK_NO_FOLLOW : 0;
	walk |= create ? KAOS_FS_WALK_CREATE : 0;
	walk |= create && (flags & O_EXCL) != 0 ? KAOS_FS_WALK_EXCL : 0;
	walk |= truncate && !no_follow ? KAOS_FS_WALK_TRUNCATE : 0;
	Found found;
	if (const int r = find(at, path, walk, mode & 0777 & ~umask_now(), found); r != 0) {
		return r;
	}
	if (found->is_link()) {
		return ELOOP;
	}
	if (found->is_dir() && (write || create)) {
		return EISDIR;
	}
	const uint32_t rights = found->info.rights;
	if ((read && (rights & KAOS_FS_READ) == 0) || (write && (rights & KAOS_FS_WRITE) == 0)) {
		return EACCES;
	}
	if (truncate && no_follow && kind_of(found) == Kind::File && found->info.size != 0) {
		const Critical whole;
		const fs::status_t s = done_once([&] {
			return session_of(found->fid)
			    ->set_stat(me(), found->fid.number, KAOS_FS_SET_SIZE, kaos_node_info{});
		});
		if (s != 0) {
			return to_errno(s);
		}
	}
	Ref file;
	if (const int r = file_of(found, found.null ? Kind::Null : kind_of(found), file); r != 0) {
		return r;
	}
	file->readable = read;
	file->writable = write;
	file->status_flags = static_cast<uint32_t>(flags) & kStatusFlags;
	out = static_cast<Ref&&>(file);
	return 0;
}

int set_working_directory(Ref directory)
{
	if (directory->kind != Kind::Directory && directory->kind != Kind::Names) {
		return ENOTDIR;
	}
	Ref old;
	const Hold hold(g_place_lock); // `old` is given back after it
	old = Ref(g_place);
	g_place = directory.take();
	return 0;
}

unsigned umask_now()
{
	return __atomic_load_n(&g_umask, __ATOMIC_RELAXED);
}
unsigned set_umask(unsigned mask)
{
	return __atomic_exchange_n(&g_umask, mask & 0777, __ATOMIC_RELAXED);
}

// ---- The start ----------------------------------------------------------------------------------

namespace {

// To syslog_daemon, a record for each line.
void log_lines(kstd::StrView text)
{
	const kaos_handle_t server = g_team.startup.slot(KAOS_SLOT_SYSLOG);
	kaos::log::Writer log(server);
	while (server != 0 && !text.empty()) {
		size_t end = 0;
		while (end < text.size() && text[end] != '\n') {
			end++;
		}
		constexpr uint32_t kUserInfo = 1 << KAOS_LOG_FACILITY_SHIFT | 6;
		if (end != 0 && !log.write(me(), kUserInfo, text.substr(0, end))) {
			return;
		}
		text = text.substr(end < text.size() ? end + 1 : end);
	}
}

// What the parent gave (LLD-10.3 §4.3). Null: it cannot be had, or its kind is not known.
Ref given_file(const kaos_startup_fd& f)
{
	const int access = static_cast<int>(f.status_flags) & (O_ACCMODE | O_EXEC);
	const bool node = f.kind == KAOS_FD_FILE || f.kind == KAOS_FD_DIRECTORY;
	// The kinds that are made of handles, and how many.
	const uint32_t count = f.kind == KAOS_FD_PIPE_READ || f.kind == KAOS_FD_PIPE_WRITE
	                           ? uint32_t{pty::kPipeHandles}
	                       : f.kind == KAOS_FD_TERMINAL ? pty::kHandles
	                                                    : 0;
	if ((!node && count == 0 && f.kind != KAOS_FD_NULL && f.kind != KAOS_FD_LOG) ||
	    (count != 0 && f.slots != count)) {
		return Ref();
	}
	Ref file(new_file(static_cast<Kind>(f.kind)));
	if (!file) {
		return Ref();
	}
	file->readable = (access & O_ACCMODE) != O_WRONLY && (access & O_EXEC) == 0;
	file->writable = (access & O_ACCMODE) != O_RDONLY;
	file->status_flags = f.status_flags & kStatusFlags;
	file->offset = f.offset;
	kaos_handle_t handles[pty::kHandles]{};
	for (uint32_t i = 0; i < count; i++) {
		handles[i] = g_team.startup.slots()[f.slot + i].handle;
	}
	if (count == pty::kPipeHandles) {
		PipeHandles four;
		memcpy(four.at, handles, sizeof four.at);
		file->pipe = PipeEnd::open(four, f.kind == KAOS_FD_PIPE_WRITE);
	} else if (count != 0) {
		file->terminal = Terminal::open(handles);
	}
	if (count != 0 && file->pipe == nullptr && file->terminal == nullptr) {
		return Ref();
	}
	if (node) {
		const kaos_startup_slot& s = g_team.startup.slots()[f.slot];
		const auto volume = static_cast<uint32_t>(s.aux);
		if (f.slots != 1 || names() == nullptr ||
		    asked([&] { return g_names->redeem(me(), s.handle, volume, file->fid); }) != 0) {
			return Ref();
		}
		(void)call(KAOS_SYS_CAP_CLOSE, s.handle);
		file->kind =
		    volume == KAOS_VOLUME_DEV && f.kind == KAOS_FD_FILE ? Kind::Device : file->kind;
	}
	return file;
}

} // namespace

bool files_start()
{
	const kaos_startup_header& h = g_team.startup.header();
	g_names = new (g_room) fs::Namespace(g_team.startup.slot(KAOS_SLOT_VFS));
	for (uint32_t i = 0; i < h.mount_count; i++) {
		const kaos_startup_mount& m = g_team.startup.mounts()[i];
		if (const char* const path = g_team.startup.string(m.path); path != nullptr) {
			(void)g_names->add_mount(path, static_cast<uint32_t>(m.volume),
			                         g_team.startup.slot(m.slot), m.rights);
			g_loaded = true;
		}
	}
	const auto standard = [](int fd, Kind kind) {
		Ref file(new_file(kind));
		if (!file) {
			return false;
		}
		file->readable = kind == Kind::Null;
		file->writable = true;
		return fd_put(fd, file, 0) == fd;
	};
	if (h.fd_count == 0) { // a service: its output is the log's
		return standard(0, Kind::Null) && standard(1, Kind::Log) && standard(2, Kind::Log);
	}
	set_umask(h.umask);
	for (uint32_t i = 0; i < h.fd_count; i++) {
		const kaos_startup_fd* const f = g_team.startup.fds();
		uint32_t same = 0;
		while (f[same].record != f[i].record) {
			same++;
		}
		// Without one of them the program does not begin: another file would get its number.
		Ref file = same != i ? fd_get(static_cast<int>(f[same].fd)) : given_file(f[i]);
		if (!file || fd_put(static_cast<int>(f[i].fd), file, 0) < 0) {
			return false;
		}
	}
	return true;
}

// ---- Reading and writing ------------------------------------------------------------------------

int64_t read_at(const OpenFile& file, void* data, size_t size, uint64_t offset)
{
	const Critical whole;
	fs::Session* const s = session_of(file.fid);
	auto* const to = static_cast<std::byte*>(data);
	size_t done = 0;
	while (s != nullptr && done < size) {
		size_t n = 0;
		const fs::status_t st = asked([&] {
			return s->read(me(), file.fid.number, offset + done, {to + done, size - done}, n);
		});
		if (st != 0) {
			return done != 0 ? static_cast<int64_t>(done) : to_errno(st);
		}
		if (n == 0) {
			break;
		}
		done += n;
	}
	return s != nullptr ? static_cast<int64_t>(done) : ENXIO;
}

namespace {

// `offset`: null appends, and `end` is where that ended.
int64_t write_at(const OpenFile& file, const void* data, size_t size, const uint64_t* offset,
                 uint64_t& end)
{
	const Critical whole;
	fs::Session* const s = session_of(file.fid);
	if (s == nullptr) {
		return ENXIO;
	}
	const auto* const from = static_cast<const std::byte*>(data);
	size_t done = 0;
	fs::status_t st = 0;
	while (st == 0 && done < size) {
		size_t n = size - done < KAOS_FS_AREA ? size - done : size_t{KAOS_FS_AREA};
		st = done_once([&] {
			return offset != nullptr
			           ? s->write(me(), file.fid.number, *offset + done, {from + done, n}, n)
					   : s->append(me(), file.fid.number, {from + done, n}, end);
		});
		if (st == 0 && n == 0) {
			st = EIO;
		}
		done += st == 0 ? n : 0;
	}
	if (st == 0 && (file.status_flags & (O_SYNC | O_DSYNC)) != 0) {
		st = done_once(
		    [&] { return s->sync(me(), file.fid.number, (file.status_flags & O_SYNC) == 0); });
		done = st == 0 ? done : 0;
	}
	return done != 0 || st == 0 ? static_cast<int64_t>(done) : to_errno(st);
}

constexpr size_t kMost = INT64_MAX;

} // namespace

} // namespace kaos::root

using namespace kaos::root;
namespace fs = kaos::fs;

extern "C" {

// The kernel's, or syslog_daemon's for a team that has not the authority.
void kaos_root_log(const char* text, size_t size)
{
	while (size != 0) {
		const size_t n = size < kLogMax ? size : kLogMax;
		if (call(KAOS_SYS_LOG_WRITE, to_word(text), n).status == KAOS_NO_RIGHTS) {
			log_lines({text, n});
		}
		text += n;
		size -= n;
	}
}

int64_t kaos_root_read(int fd, void* data, size_t size)
{
	const Ref file = fd_get(fd);
	if (!file || !file->readable) {
		return file && file->kind == Kind::Directory ? EISDIR : EBADF;
	}
	if (size > kMost) {
		return EINVAL;
	}
	switch (file->kind) {
	case Kind::File: {
		const Hold hold(file->offset_lock);
		const int64_t n = read_at(*file, data, size, file->offset);
		file->offset += n > 0 ? static_cast<uint64_t>(n) : 0;
		return n;
	}
	case Kind::Directory:
	case Kind::Names:
		return EISDIR;
	case Kind::Null:
		return 0;
	case Kind::PipeRead:
		return read_pipe(*file, *file->pipe, data, size, {.no_wait = file->no_wait()});
	case Kind::Terminal:
		return read_terminal(*file, data, size);
	default:
		return ENXIO;
	}
}

int64_t kaos_root_write(int fd, const void* data, size_t size)
{
	const Ref file = fd_get(fd);
	if (!file || !file->writable) {
		return EBADF;
	}
	if (size > kMost) {
		return EINVAL;
	}
	switch (file->kind) {
	case Kind::File: {
		const Hold hold(file->offset_lock);
		const bool append =
		    (__atomic_load_n(&file->status_flags, __ATOMIC_RELAXED) & O_APPEND) != 0;
		const uint64_t at = file->offset;
		uint64_t end = at;
		const int64_t n = write_at(*file, data, size, append ? nullptr : &at, end);
		if (n > 0) {
			file->offset = append ? end : at + static_cast<uint64_t>(n);
		}
		return n;
	}
	case Kind::Log:
		kaos_root_log(static_cast<const char*>(data), size);
		return static_cast<int64_t>(size);
	case Kind::Null:
		return static_cast<int64_t>(size);
	case Kind::PipeWrite: {
		const int64_t n = write_pipe(*file, *file->pipe, data, size, file->no_wait());
		if (n == EPIPE) {
			raise_here(SIGPIPE, SI_USER);
		}
		return n;
	}
	case Kind::Terminal:
		return write_terminal(*file, data, size);
	default:
		return ENXIO;
	}
}

int64_t kaos_root_seek(int fd, int64_t offset, int whence)
{
	const Ref file = fd_get(fd);
	if (!file) {
		return EBADF;
	}
	if (file->kind == Kind::Log || file->pipe != nullptr || file->terminal != nullptr) {
		return ESPIPE;
	}
	if (file->kind == Kind::Null) {
		return 0;
	}
	const Hold hold(file->offset_lock);
	int64_t from = 0;
	if (whence == SEEK_CUR) {
		from = static_cast<int64_t>(file->offset);
	} else if (whence == SEEK_END) {
		kaos_node_info info{};
		fs::Session* const s = session_of(file->fid);
		if (s == nullptr) {
			return ENXIO;
		}
		const fs::status_t st = asked([&] { return s->stat(me(), file->fid.number, info); });
		if (st != 0) {
			return to_errno(st);
		}
		from = static_cast<int64_t>(info.size);
	} else if (whence != SEEK_SET) {
		return EINVAL;
	}
	int64_t to = 0;
	if (__builtin_add_overflow(from, offset, &to)) {
		return EOVERFLOW;
	}
	if (to < 0) {
		return EINVAL;
	}
	file->offset = static_cast<uint64_t>(to);
	return to;
}

int kaos_root_open(const char* path, int flags, unsigned mode)
{
	Ref file;
	const int r = open_file(AT_FDCWD, path, flags, mode, file);
	return r != 0 ? r : fd_install(file, (flags & O_CLOEXEC) != 0 ? FD_CLOEXEC : 0, 0);
}

int kaos_root_close(int fd)
{
	OpenFile* const file = g_table.remove(fd);
	return file != nullptr ? release(file) : EBADF;
}

int kaos_root_replace(int fd, int at)
{
	if (fd == at) {
		return at;
	}
	Ref file = fd_get(fd);
	const int r = file ? fd_put(at, file, 0) : EBADF;
	if (r >= 0) {
		(void)kaos_root_close(fd);
	}
	return r;
}

int kaos_root_get_flags(int fd)
{
	const Ref file = fd_get(fd);
	if (!file) {
		return EBADF;
	}
	const int access = !file->writable ? O_RDONLY : file->readable ? O_RDWR : O_WRONLY;
	return access | static_cast<int>(__atomic_load_n(&file->status_flags, __ATOMIC_RELAXED));
}

int kaos_root_set_flags(int fd, int flags)
{
	constexpr uint32_t kChange = O_APPEND | O_NONBLOCK;
	const Ref file = fd_get(fd);
	if (!file) {
		return EBADF;
	}
	uint32_t was = __atomic_load_n(&file->status_flags, __ATOMIC_RELAXED);
	while (!__atomic_compare_exchange_n(&file->status_flags, &was,
	                                    (was & ~kChange) | (static_cast<uint32_t>(flags) & kChange),
	                                    true, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
	}
	return 0;
}

// For libbe, which was compiled with the same header (LLD-06.2 §5.1): the team's one namespace.
// Null: there is no file system, or that header was another.
void* __kaos_namespace(size_t size)
{
	return size == sizeof(kaos::fs::Namespace) ? names() : nullptr;
}

} // extern "C"

namespace {

int64_t answer(int64_t r)
{
	return r >= 0 ? r : fail(static_cast<int>(r));
}
int answer(int r)
{
	return r >= 0 ? r : fail(r);
}

int64_t transfer_at(int fd, uint64_t offset, bool write, void* data, size_t size)
{
	const Ref file = fd_get(fd);
	if (!file || !(write ? file->writable : file->readable)) {
		return EBADF;
	}
	switch (file->kind) {
	case Kind::File:
		break;
	case Kind::Directory:
	case Kind::Names:
		return EISDIR;
	case Kind::Null:
		return write ? static_cast<int64_t>(size) : 0;
	default:
		return ESPIPE;
	}
	if (size > kMost || offset > kMost) {
		return EINVAL;
	}
	uint64_t end = 0;
	return write ? write_at(*file, data, size, &offset, end) : read_at(*file, data, size, offset);
}

// 0, or an errno value: the parts are sound.
int check_parts(const struct iovec* parts, int count)
{
	size_t total = 0;
	if (count <= 0 || count > IOV_MAX) {
		return EINVAL;
	}
	for (int i = 0; i < count; i++) {
		if (__builtin_add_overflow(total, parts[i].iov_len, &total) || total > kMost) {
			return EINVAL;
		}
	}
	return 0;
}

int duplicate(int fd, int lowest, uint32_t flags)
{
	Ref file = fd_get(fd);
	if (!file) {
		return EBADF;
	}
	return lowest < 0 || lowest >= static_cast<int>(kOpenMax) ? EINVAL
	                                                          : fd_install(file, flags, lowest);
}

} // namespace

extern "C" {

ssize_t read(int fd, void* data, size_t size) noexcept
{
	return answer(kaos_root_read(fd, data, size));
}
ssize_t write(int fd, const void* data, size_t size) noexcept
{
	return answer(kaos_root_write(fd, data, size));
}
ssize_t pread(int fd, void* data, size_t size, off_t offset) noexcept
{
	return answer(transfer_at(fd, static_cast<uint64_t>(offset), false, data, size));
}
ssize_t pwrite(int fd, const void* data, size_t size, off_t offset) noexcept
{
	return answer(
	    transfer_at(fd, static_cast<uint64_t>(offset), true, const_cast<void*>(data), size));
}

ssize_t readv(int fd, const struct iovec* parts, int count) noexcept
{
	if (const int r = check_parts(parts, count); r != 0) {
		return fail(r);
	}
	ssize_t total = 0;
	for (int i = 0; i < count; i++) {
		const int64_t n = kaos_root_read(fd, parts[i].iov_base, parts[i].iov_len);
		if (n < 0) {
			return total != 0 ? total : answer(n);
		}
		total += n;
		if (static_cast<size_t>(n) < parts[i].iov_len) {
			break;
		}
	}
	return total;
}

ssize_t writev(int fd, const struct iovec* parts, int count) noexcept
{
	if (const int r = check_parts(parts, count); r != 0) {
		return fail(r);
	}
	ssize_t total = 0;
	for (int i = 0; i < count; i++) {
		const int64_t n = kaos_root_write(fd, parts[i].iov_base, parts[i].iov_len);
		if (n < 0) {
			return total != 0 ? total : answer(n);
		}
		total += n;
		if (static_cast<size_t>(n) < parts[i].iov_len) {
			break;
		}
	}
	return total;
}

off_t lseek(int fd, off_t offset, int whence) noexcept
{
	return answer(kaos_root_seek(fd, offset, whence));
}

int close(int fd) noexcept
{
	return answer(kaos_root_close(fd));
}

int dup(int fd) noexcept
{
	return answer(duplicate(fd, 0, 0));
}

int dup2(int fd, int to) noexcept
{
	Ref file = fd_get(fd);
	if (!file) {
		return fail(EBADF);
	}
	return fd == to ? fd : answer(fd_put(to, file, 0));
}

int fcntl(int fd, int command, ...) noexcept
{
	va_list list;
	va_start(list, command);
	const int argument =
	    command == F_DUPFD || command == F_DUPFD_CLOEXEC || command == F_SETFD || command == F_SETFL
	        ? va_arg(list, int)
	        : 0;
	va_end(list);
	switch (command) {
	case F_DUPFD:
	case F_DUPFD_CLOEXEC:
		return answer(duplicate(fd, argument, command == F_DUPFD ? 0 : FD_CLOEXEC));
	case F_GETFD: {
		uint32_t flags = 0;
		const Ref file(g_table.find(fd, &flags));
		return file ? static_cast<int>(flags) : fail(EBADF);
	}
	case F_SETFD:
		return g_table.set_flags(fd, static_cast<uint32_t>(argument) & FD_CLOEXEC) ? 0
		                                                                           : fail(EBADF);
	case F_GETFL:
		return answer(kaos_root_get_flags(fd));
	case F_SETFL:
		return answer(kaos_root_set_flags(fd, argument));
	case F_GETLK:
	case F_SETLK:
	case F_SETLKW:
		return fail(fd_get(fd) ? ENOLCK : EBADF);
	default:
		return fail(EINVAL);
	}
}

} // extern "C"
