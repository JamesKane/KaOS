// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The functions that take a path, and those on what an open file is (LLD-10.1 §4.4).
#include "open_file.hpp"

#include <limits.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <unistd.h>

using namespace kaos::root;
namespace fs = kaos::fs;

namespace {

constexpr unsigned kReadOnly = 1; // ST_RDONLY

int answer(int r)
{
	return r >= 0 ? r : fail(r);
}

void to_time(int64_t ns, struct timespec& to)
{
	to.tv_sec = ns / 1'000'000'000;
	to.tv_nsec = ns % 1'000'000'000;
	if (to.tv_nsec < 0) { // before 1970
		to.tv_sec -= 1;
		to.tv_nsec += 1'000'000'000;
	}
}

void to_stat(const kaos_node_info& info, struct stat& st)
{
	st = {};
	st.st_dev = static_cast<dev_t>(info.volume);
	st.st_ino = info.ino;
	st.st_mode = info.mode;
	st.st_nlink = static_cast<nlink_t>(info.links);
	st.st_uid = info.uid;
	st.st_gid = info.gid;
	st.st_rdev =
	    (info.mode & KAOS_MODE_TYPE) == KAOS_MODE_DEVICE ? static_cast<dev_t>(info.ino) : 0;
	st.st_size = static_cast<off_t>(info.size);
	st.st_blksize = static_cast<blksize_t>(info.io_size);
	st.st_blocks = static_cast<blkcnt_t>(info.allocated / 512);
	to_time(info.accessed, st.st_atim);
	to_time(info.modified, st.st_mtim);
	to_time(info.changed, st.st_ctim);
}

// What an open file is. 0, or an errno value.
int info_of(const OpenFile& file, kaos_node_info& info)
{
	info = {};
	info.links = 1;
	info.uid = info.gid = getuid();
	info.io_size = kPage;
	if (file.kind == Kind::Null || file.kind == Kind::Log) {
		info.mode = KAOS_MODE_DEVICE | 0666;
		return 0;
	}
	if (file.terminal != nullptr) {
		info.mode = KAOS_MODE_DEVICE | 0620;
		return 0;
	}
	if (file.pipe != nullptr) {
		info.mode = S_IFIFO | 0600;
		return 0;
	}
	if (file.kind == Kind::Names) {
		Found found;
		const int r = find(AT_FDCWD, file.path, 0, 0, found);
		info = found->info;
		return r;
	}
	const Critical whole;
	fs::Session* const s = session_of(file.fid);
	return s != nullptr ? to_errno(asked([&] { return s->stat(me(), file.fid.number, info); }))
	                    : ENXIO;
}

// The file system is asked to change a node.
template <class Do> int change(fs::Fid fid, Do act)
{
	const Critical whole;
	fs::Session* const s = fid ? session_of(fid) : nullptr;
	return s != nullptr ? to_errno(done_once([&] { return act(*s, fid.number); })) : EACCES;
}

int set_stat(fs::Fid fid, uint32_t mask, const kaos_node_info& with)
{
	return change(fid, [&](fs::Session& s, uint32_t n) { return s.set_stat(me(), n, mask, with); });
}

int find_for(int at, const char* path, int flags, int follow_flag, bool follow, Found& out)
{
	const bool given = (flags & follow_flag) != 0;
	return find(at, path, given == follow ? 0 : uint32_t{KAOS_FS_WALK_NO_FOLLOW}, 0, out);
}

int stat_at(int at, const char* path, struct stat* st, bool follow)
{
	Found found;
	const int r = find(at, path, follow ? 0 : uint32_t{KAOS_FS_WALK_NO_FOLLOW}, 0, found);
	if (r == 0) {
		to_stat(found->info, *st);
	}
	return r;
}

int set_mode(fs::Fid fid, mode_t mode)
{
	kaos_node_info with{};
	with.mode = mode & 07777;
	return set_stat(fid, KAOS_FS_SET_MODE, with);
}

// Every file is the one user's: there is nobody to give it to.
int set_owner(uid_t user, gid_t group)
{
	const auto fine = [](uint32_t id, uint32_t own) { return id == own || id == ~uint32_t{0}; };
	return fine(user, getuid()) && fine(group, getgid()) ? 0 : EPERM;
}

int set_times(fs::Fid fid, const struct timespec* times)
{
	kaos_node_info with{};
	uint32_t mask = 0;
	const auto now = static_cast<int64_t>(realtime_ns());
	const auto take = [&](const struct timespec* t, uint32_t bit, int64_t& to) {
		if (t != nullptr && t->tv_nsec == UTIME_OMIT) {
			return true;
		}
		mask |= bit;
		if (t == nullptr || t->tv_nsec == UTIME_NOW) {
			to = now;
			return true;
		}
		return t->tv_nsec >= 0 && t->tv_nsec < 1'000'000'000 &&
		       !__builtin_mul_overflow(t->tv_sec, 1'000'000'000, &to) &&
		       !__builtin_add_overflow(to, t->tv_nsec, &to);
	};
	if (!take(times, KAOS_FS_SET_ACCESSED, with.accessed) ||
	    !take(times != nullptr ? times + 1 : nullptr, KAOS_FS_SET_MODIFIED, with.modified)) {
		return EINVAL;
	}
	return mask != 0 ? set_stat(fid, mask, with) : 0;
}

int set_size(fs::Fid fid, off_t size)
{
	kaos_node_info with{};
	with.size = static_cast<uint64_t>(size);
	return size >= 0 ? set_stat(fid, KAOS_FS_SET_SIZE, with) : EINVAL;
}

int volume_info(fs::Fid fid, struct statvfs& out)
{
	out = {};
	out.f_bsize = out.f_frsize = kPage;
	out.f_namemax = NAME_MAX;
	out.f_flag = kReadOnly;
	if (!fid) {
		return 0;
	}
	const Critical whole;
	kaos_fs_info info{};
	fs::Session* const s = session_of(fid);
	const int r = s != nullptr ? to_errno(asked([&] { return s->info(me(), info); })) : ENXIO;
	if (r == 0) {
		out.f_bsize = out.f_frsize = info.block_size;
		out.f_blocks = static_cast<fsblkcnt_t>(info.blocks);
		out.f_bfree = out.f_bavail = static_cast<fsblkcnt_t>(info.free_blocks);
		out.f_files = static_cast<fsfilcnt_t>(info.nodes);
		out.f_ffree = out.f_favail = static_cast<fsfilcnt_t>(info.free_nodes);
		out.f_fsid = info.volume;
		out.f_flag = (info.flags & KAOS_FS_IS_READONLY) != 0 ? kReadOnly : 0;
	}
	return r;
}

// Of a walk that is refused for a right: is it the volume that nobody may write to?
int denied(fs::Fid fid)
{
	struct statvfs v{};
	return volume_info(fid, v) == 0 && fid && (v.f_flag & kReadOnly) != 0 ? EROFS : EACCES;
}

int remove_at(int at, const char* path, uint32_t flags)
{
	Found directory;
	char name[KAOS_FS_NAME_MAX + 1];
	bool slash = false;
	if (const int r = find_parent(at, path, directory, name, slash); r != 0) {
		return r;
	}
	if (slash && flags == KAOS_FS_REMOVE_NO_DIR) {
		return ENOTDIR;
	}
	return change(directory->fid,
	              [&](fs::Session& s, uint32_t n) { return s.remove(me(), n, name, flags, 0); });
}

int make_directory(int at, const char* path, mode_t mode)
{
	Found found;
	return find(at, path, uint32_t{KAOS_FS_WALK_CREATE} | KAOS_FS_WALK_EXCL | KAOS_FS_WALK_MAKE_DIR,
	            mode & 01777 & ~umask_now(), found);
}

int link_at(int at, const char* path, int to_at, const char* to, int flags)
{
	if ((flags & ~AT_SYMLINK_FOLLOW) != 0) {
		return EINVAL;
	}
	Found file, directory;
	char name[KAOS_FS_NAME_MAX + 1];
	bool slash = false;
	int r = find_for(at, path, flags, AT_SYMLINK_FOLLOW, true, file);
	if (r == 0) {
		r = find_parent(to_at, to, directory, name, slash);
	}
	if (r != 0 || file->is_dir() || slash) {
		return r != 0 ? r : file->is_dir() ? EPERM : ENOENT;
	}
	if (file->fid.volume != directory->fid.volume) {
		return EXDEV;
	}
	return change(directory->fid, [&](fs::Session& s, uint32_t n) {
		return s.link(me(), file->fid.number, n, name);
	});
}

int symlink_at(const char* target, int at, const char* path)
{
	Found directory;
	char name[KAOS_FS_NAME_MAX + 1];
	bool slash = false;
	if (*target == 0) {
		return ENOENT;
	}
	if (const int r = find_parent(at, path, directory, name, slash); r != 0) {
		return r;
	}
	return slash ? ENOENT : change(directory->fid, [&](fs::Session& s, uint32_t n) {
		return s.symlink(me(), n, name, target);
	});
}

int64_t read_link_at(int at, const char* path, char* to, size_t size)
{
	Found found;
	if (const int r = find(at, path, KAOS_FS_WALK_NO_FOLLOW, 0, found); r != 0) {
		return r;
	}
	if (!found->is_link() || size == 0) {
		return EINVAL;
	}
	const Critical whole;
	char text[KAOS_FS_PATH_MAX + 1];
	size_t length = 0;
	fs::Session* const s = session_of(found->fid);
	const int r =
	    to_errno(asked([&] { return s->read_link(me(), found->fid.number, text, length); }));
	if (r != 0) {
		return r;
	}
	length = length < size ? length : size; // POSIX: cut, and nobody is told
	memcpy(to, text, length);
	return static_cast<int64_t>(length);
}

int rename_at(int at, const char* path, int to_at, const char* to)
{
	Found from_dir, to_dir;
	char name[KAOS_FS_NAME_MAX + 1], to_name[KAOS_FS_NAME_MAX + 1];
	bool slash = false, to_slash = false;
	int r = find_parent(at, path, from_dir, name, slash);
	if (r == 0) {
		r = find_parent(to_at, to, to_dir, to_name, to_slash);
	}
	if (r != 0) {
		return r;
	}
	if (slash || to_slash) { // it says that it is a directory
		Found node;
		r = find(at, path, KAOS_FS_WALK_NO_FOLLOW, 0, node);
		if (r != 0 || !node->is_dir()) {
			return r != 0 ? r : ENOTDIR;
		}
	}
	if (from_dir->fid.volume != to_dir->fid.volume) {
		return EXDEV;
	}
	return change(from_dir->fid, [&](fs::Session& s, uint32_t n) {
		return s.rename(me(), n, name, to_dir->fid.number, to_name, 0);
	});
}

int access_at(int at, const char* path, int mode, int flags)
{
	if ((mode & ~(R_OK | W_OK | X_OK)) != 0 || (flags & ~(AT_EACCESS | AT_SYMLINK_NOFOLLOW)) != 0) {
		return EINVAL;
	}
	Found found;
	if (const int r = find_for(at, path, flags, AT_SYMLINK_NOFOLLOW, false, found); r != 0) {
		return r;
	}
	const uint32_t rights = found->info.rights;
	const auto has = [&](uint32_t bits) { return (rights & bits) == bits; };
	if ((mode & W_OK) != 0) {
		const uint32_t need =
		    found->is_dir() ? uint32_t{KAOS_FS_CREATE} | KAOS_FS_DELETE : uint32_t{KAOS_FS_WRITE};
		struct statvfs v{};
		if (!has(need)) {
			return denied(found->fid);
		}
		if (!found.null && volume_info(found->fid, v) == 0 && (v.f_flag & kReadOnly) != 0) {
			return EROFS;
		}
	}
	if ((mode & R_OK) != 0 && !has(KAOS_FS_READ)) {
		return EACCES;
	}
	if ((mode & X_OK) != 0 && !found->is_dir() &&
	    (!has(KAOS_FS_EXECUTE) || (found->info.mode & 0111) == 0)) {
		return EACCES;
	}
	return 0;
}

int open_fd(int at, const char* path, int flags, mode_t mode)
{
	Ref file;
	int r = open_file(at, path, flags, mode, file);
	if (r == EACCES && (flags & (O_ACCMODE | O_CREAT)) != O_RDONLY) {
		// A volume that nobody may write to has its own error.
		Found found;
		char name[KAOS_FS_NAME_MAX + 1];
		bool slash = false;
		r = find_parent(at, path, found, name, slash) == 0 ? denied(found->fid) : r;
	}
	return r != 0 ? r : fd_install(file, (flags & O_CLOEXEC) != 0 ? FD_CLOEXEC : 0, 0);
}

int sync_file(int fd, bool data_only)
{
	const Ref file = fd_get(fd);
	if (!file) {
		return EBADF;
	}
	switch (file->kind) {
	case Kind::File:
	case Kind::Directory:
		return change(file->fid,
		              [&](fs::Session& s, uint32_t n) { return s.sync(me(), n, data_only); });
	case Kind::Names:
		return 0;
	default:
		return EINVAL;
	}
}

// The mode is there if the flags say that a file may be made.
mode_t mode_of(int flags, va_list list)
{
	return (flags & O_CREAT) != 0 ? va_arg(list, mode_t) : 0;
}

struct Times {
	struct timespec t[2] = {};
	explicit Times(const struct timeval* from)
	{
		for (int i = 0; i < 2 && from != nullptr; i++) {
			t[i] = {.tv_sec = from[i].tv_sec, .tv_nsec = from[i].tv_usec * 1000};
		}
	}
};

} // namespace

extern "C" {

int open(const char* path, int flags, ...) noexcept
{
	va_list list;
	va_start(list, flags);
	const mode_t mode = mode_of(flags, list);
	va_end(list);
	return answer(open_fd(AT_FDCWD, path, flags, mode));
}
int openat(int at, const char* path, int flags, ...) noexcept
{
	va_list list;
	va_start(list, flags);
	const mode_t mode = mode_of(flags, list);
	va_end(list);
	return answer(open_fd(at, path, flags, mode));
}
int creat(const char* path, mode_t mode) noexcept
{
	return answer(open_fd(AT_FDCWD, path, O_WRONLY | O_CREAT | O_TRUNC, mode));
}

int posix_fallocate(int fd, off_t offset, off_t size) noexcept
{
	const Ref file = fd_get(fd);
	if (!file || !file->writable) {
		return EBADF;
	}
	if (offset < 0 || size <= 0) {
		return EINVAL;
	}
	if (file->kind != Kind::File) {
		return ENODEV;
	}
	off_t end = 0;
	if (__builtin_add_overflow(offset, size, &end)) {
		return EFBIG;
	}
	return change(file->fid, [&](fs::Session& s, uint32_t n) {
		return s.preallocate(me(), n, static_cast<uint64_t>(offset), static_cast<uint64_t>(size));
	});
}

int access(const char* path, int mode) noexcept
{
	return answer(access_at(AT_FDCWD, path, mode, 0));
}
int faccessat(int at, const char* path, int mode, int flags) noexcept
{
	return answer(access_at(at, path, mode, flags));
}

int chdir(const char* path) noexcept
{
	Ref file;
	int r = open_file(AT_FDCWD, path, O_SEARCH | O_DIRECTORY, 0, file);
	if (r == 0) {
		r = set_working_directory(static_cast<Ref&&>(file));
	}
	return answer(r);
}
int fchdir(int fd) noexcept
{
	Ref file = fd_get(fd);
	return answer(file ? set_working_directory(static_cast<Ref&&>(file)) : EBADF);
}
char* getcwd(char* to, size_t size) noexcept
{
	char path[PATH_MAX];
	size_t length = 0;
	int r = to != nullptr && size == 0 ? EINVAL : 0;
	if (r == 0) {
		const Critical whole;
		Ref here;
		r = base_of(AT_FDCWD, ".", here);
		if (r == 0) {
			r = to_errno(
			    asked([&] { return Paths(*names()).path_of(me(), here->base(), path, length); }));
		}
	}
	if (r == 0 && to != nullptr && length >= size) {
		r = ERANGE;
	}
	if (r != 0) {
		errno = r;
		return nullptr;
	}
	if (to == nullptr) {
		return strdup(path);
	}
	memcpy(to, path, length + 1);
	return to;
}
char* realpath(const char* __restrict path, char* __restrict to) noexcept
{
	char whole_path[PATH_MAX];
	size_t length = 0;
	int r = 0;
	{
		const Critical whole;
		Ref base;
		r = path == nullptr ? EINVAL : base_of(AT_FDCWD, path, base);
		fs::Namespace* const ns = r == 0 ? names() : nullptr;
		if (r == 0) {
			r = ns == nullptr ? ENOENT : to_errno(asked([&] {
				return Paths(*ns).real(me(), base ? base->base() : Base{}, path, whole_path,
				                       length);
			}));
		}
	}
	if (r != 0) {
		errno = r;
		return nullptr;
	}
	if (to == nullptr) {
		return strdup(whole_path);
	}
	memcpy(to, whole_path, length + 1);
	return to;
}

int chmod(const char* path, mode_t mode) noexcept
{
	return fchmodat(AT_FDCWD, path, mode, 0);
}
int fchmod(int fd, mode_t mode) noexcept
{
	const Ref file = fd_get(fd);
	return answer(!file ? EBADF : file->has_node() ? set_mode(file->fid, mode) : EINVAL);
}
int fchmodat(int at, const char* path, mode_t mode, int flags) noexcept
{
	Found found;
	if ((flags & ~AT_SYMLINK_NOFOLLOW) != 0) {
		return fail(EINVAL);
	}
	const int r = find_for(at, path, flags, AT_SYMLINK_NOFOLLOW, false, found);
	return answer(r != 0 ? r : found->is_link() ? EOPNOTSUPP : set_mode(found->fid, mode));
}
int chown(const char* path, uid_t user, gid_t group) noexcept
{
	Found found;
	const int r = find(AT_FDCWD, path, 0, 0, found);
	return answer(r != 0 ? r : set_owner(user, group));
}
int fchown(int fd, uid_t user, gid_t group) noexcept
{
	return answer(fd_get(fd) ? set_owner(user, group) : EBADF);
}

int fsync(int fd) noexcept
{
	return answer(sync_file(fd, false));
}
int fdatasync(int fd) noexcept
{
	return answer(sync_file(fd, true));
}
int ftruncate(int fd, off_t size) noexcept
{
	const Ref file = fd_get(fd);
	if (!file) {
		return fail(EBADF);
	}
	return answer(file->kind != Kind::File || !file->writable ? EINVAL : set_size(file->fid, size));
}
int truncate(const char* path, off_t size) noexcept
{
	Found found;
	const int r = find(AT_FDCWD, path, 0, 0, found);
	return answer(r != 0 ? r : found->is_dir() ? EISDIR : set_size(found->fid, size));
}

int link(const char* path, const char* to) noexcept
{
	return answer(link_at(AT_FDCWD, path, AT_FDCWD, to, 0));
}
int linkat(int at, const char* path, int to_at, const char* to, int flags) noexcept
{
	return answer(link_at(at, path, to_at, to, flags));
}
int symlink(const char* target, const char* path) noexcept
{
	return answer(symlink_at(target, AT_FDCWD, path));
}
int symlinkat(const char* target, int at, const char* path) noexcept
{
	return answer(symlink_at(target, at, path));
}
ssize_t readlink(const char* __restrict path, char* __restrict to, size_t size) noexcept
{
	return readlinkat(AT_FDCWD, path, to, size);
}
ssize_t readlinkat(int at, const char* __restrict path, char* __restrict to, size_t size) noexcept
{
	const int64_t r = read_link_at(at, path, to, size);
	return r >= 0 ? r : fail(static_cast<int>(r));
}

int unlink(const char* path) noexcept
{
	return answer(remove_at(AT_FDCWD, path, KAOS_FS_REMOVE_NO_DIR));
}
int rmdir(const char* path) noexcept
{
	return answer(remove_at(AT_FDCWD, path, KAOS_FS_REMOVE_ONLY_DIR));
}
int unlinkat(int at, const char* path, int flags) noexcept
{
	if ((flags & ~AT_REMOVEDIR) != 0) {
		return fail(EINVAL);
	}
	return answer(
	    remove_at(at, path, flags != 0 ? KAOS_FS_REMOVE_ONLY_DIR : KAOS_FS_REMOVE_NO_DIR));
}
int remove(const char* path) noexcept
{
	return answer(remove_at(AT_FDCWD, path, 0));
}
int rename(const char* path, const char* to) noexcept
{
	return answer(rename_at(AT_FDCWD, path, AT_FDCWD, to));
}
int renameat(int at, const char* path, int to_at, const char* to) noexcept
{
	return answer(rename_at(at, path, to_at, to));
}
int mkdir(const char* path, mode_t mode) noexcept
{
	return answer(make_directory(AT_FDCWD, path, mode));
}
int mkdirat(int at, const char* path, mode_t mode) noexcept
{
	return answer(make_directory(at, path, mode));
}
mode_t umask(mode_t mask) noexcept
{
	return set_umask(mask);
}

int fstat(int fd, struct stat* st) noexcept
{
	const Ref file = fd_get(fd);
	kaos_node_info info{};
	const int r = file ? info_of(*file, info) : EBADF;
	if (r == 0) {
		to_stat(info, *st);
	}
	return answer(r);
}
int stat(const char* __restrict path, struct stat* __restrict st) noexcept
{
	return answer(stat_at(AT_FDCWD, path, st, true));
}
int lstat(const char* __restrict path, struct stat* __restrict st) noexcept
{
	return answer(stat_at(AT_FDCWD, path, st, false));
}
int fstatat(int at, const char* __restrict path, struct stat* __restrict st, int flags) noexcept
{
	if ((flags & ~AT_SYMLINK_NOFOLLOW) != 0) {
		return fail(EINVAL);
	}
	return answer(stat_at(at, path, st, flags == 0));
}

int futimens(int fd, const struct timespec* times) noexcept
{
	const Ref file = fd_get(fd);
	return answer(!file ? EBADF : file->has_node() ? set_times(file->fid, times) : EINVAL);
}
int utimensat(int at, const char* path, const struct timespec* times, int flags) noexcept
{
	Found found;
	if ((flags & ~AT_SYMLINK_NOFOLLOW) != 0) {
		return fail(EINVAL);
	}
	const int r = find_for(at, path, flags, AT_SYMLINK_NOFOLLOW, false, found);
	return answer(r != 0 ? r : set_times(found->fid, times));
}
int utimes(const char* path, const struct timeval* times) noexcept
{
	const Times t(times);
	return utimensat(AT_FDCWD, path, times != nullptr ? t.t : nullptr, 0);
}

int fstatvfs(int fd, struct statvfs* out) noexcept
{
	const Ref file = fd_get(fd);
	return answer(file ? volume_info(file->fid, *out) : EBADF);
}
int statvfs(const char* __restrict path, struct statvfs* __restrict out) noexcept
{
	Found found;
	const int r = find(AT_FDCWD, path, 0, 0, found);
	return answer(r != 0 ? r : volume_info(found->fid, *out));
}

} // extern "C"
