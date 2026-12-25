// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// <dirent.h> (LLD-10.1 §4.4): entries in pieces of 16 KiB, with `.` and `..` before them. A place
// in a directory is the cookie that the server gave with the entry before it.
#include "open_file.hpp"

#include <dirent.h>
#include <stdlib.h>
#include <string.h>

using namespace kaos::root;
namespace fs = kaos::fs;

// Places that are no cookies. A server's first is 0, and 0 is what telldir() says at the start:
// so `..` and the server's start have numbers that no server gives.
static constexpr uint64_t kStart = 0, kSecond = ~uint64_t{0}, kEntries = ~uint64_t{1},
                          kEnd = ~uint64_t{2};

struct DIR {
	int fd;
	Lock lock;
	uint64_t place;    // of the entry that comes next
	uint32_t at, size; // in `piece`; the entry at `at` is that of `place`
	uint64_t next;     // the cookie after the piece, 0: the directory ends with it
	bool read;         // `piece` holds what is at `place`
	alignas(8) char out[sizeof(struct dirent) + KAOS_FS_NAME_MAX + 1];
	alignas(8) std::byte piece[16384];
};

namespace {

struct dirent* put(DIR* dir, uint64_t ino, uint8_t type, const char* name, size_t size,
                   uint64_t next)
{
	auto* const e = reinterpret_cast<struct dirent*>(dir->out);
	const size_t length = offsetof(struct dirent, d_name) + size + 1;
	e->d_ino = ino;
	e->d_off = static_cast<off_t>(next);
	e->d_reclen = static_cast<unsigned short>((length + 7) & ~size_t{7});
	e->d_type = type;
	memcpy(e->d_name, name, size);
	e->d_name[size] = 0;
	dir->place = next;
	return e;
}

// The names in a directory that is only above mounts: `place` counts them.
int read_names(DIR* dir, const OpenFile& file, struct dirent*& out)
{
	const auto n = static_cast<uint32_t>(dir->place == kEntries ? 0 : dir->place);
	char name[KAOS_FS_NAME_MAX + 1];
	fs::Namespace* const ns = names();
	if (ns != nullptr && Paths(*ns).name_in(file.path, n, name)) {
		out = put(dir, n + 1, DT_DIR, name, strlen(name), n + 1);
	}
	return 0;
}

// The next entry; null in `out` at the end. 0, or an errno value.
int read_entry(DIR* dir, struct dirent*& out)
{
	out = nullptr;
	const Ref file = fd_get(dir->fd);
	if (!file || (file->kind != Kind::Directory && file->kind != Kind::Names)) {
		return EBADF;
	}
	if (dir->place == kStart || dir->place == kSecond) {
		// Their numbers are not asked for: st_ino says them, and one for a mount is another's.
		const bool first = dir->place == kStart;
		out = put(dir, 1, DT_DIR, "..", first ? 1 : 2, first ? kSecond : kEntries);
		return 0;
	}
	if (dir->place == kEnd) {
		return 0;
	}
	if (file->kind == Kind::Names) {
		return read_names(dir, *file, out);
	}
	const Critical whole;
	fs::Session* const s = session_of(file->fid);
	while (s != nullptr) {
		if (!dir->read) {
			size_t size = 0;
			const uint64_t cookie = dir->place == kEntries ? 0 : dir->place;
			const fs::status_t st = asked([&] {
				return s->read_dir(me(), file->fid.number, cookie, dir->piece, size, dir->next);
			});
			if (st != 0) {
				return to_errno(st);
			}
			dir->at = 0;
			dir->size = static_cast<uint32_t>(size);
			dir->read = true;
		}
		if (dir->at < dir->size) {
			kaos_fs_dirent e{};
			memcpy(&e, dir->piece + dir->at, sizeof e);
			const auto* const name = reinterpret_cast<const char*>(dir->piece + dir->at) + sizeof e;
			dir->at += e.size;
			// The last one's cookie is what the server said of the piece: 0 at the end.
			const uint64_t next = dir->at < dir->size ? e.cookie : dir->next;
			dir->read = dir->at < dir->size;
			out = put(dir, e.ino, e.type, name, e.name_length, next != 0 ? next : kEnd);
			return 0;
		}
		dir->read = false;
		dir->place = dir->next != 0 ? dir->next : kEnd;
		if (dir->place == kEnd) {
			return 0;
		}
	}
	return ENXIO;
}

void go_to(DIR* dir, uint64_t place)
{
	const Hold hold(dir->lock);
	dir->place = place;
	dir->read = false;
}

int compare(const void* a, const void* b, void* with)
{
	const auto by = reinterpret_cast<int (*)(const struct dirent**, const struct dirent**)>(with);
	return by(static_cast<const struct dirent**>(const_cast<void*>(a)),
	          static_cast<const struct dirent**>(const_cast<void*>(b)));
}

} // namespace

extern "C" {

DIR* fdopendir(int fd) noexcept
{
	const Ref file = fd_get(fd);
	if (!file || (file->kind != Kind::Directory && file->kind != Kind::Names)) {
		errno = file ? ENOTDIR : EBADF;
		return nullptr;
	}
	auto* const dir = static_cast<DIR*>(calloc(1, sizeof(DIR)));
	if (dir != nullptr) {
		dir->fd = fd;
	}
	return dir;
}

DIR* opendir(const char* path) noexcept
{
	const int fd = kaos_root_open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
	if (fd < 0) {
		errno = fd;
		return nullptr;
	}
	DIR* const dir = fdopendir(fd);
	if (dir == nullptr) {
		(void)kaos_root_close(fd);
	}
	return dir;
}

int closedir(DIR* dir) noexcept
{
	const int r = kaos_root_close(dir->fd);
	free(dir);
	return r == 0 ? 0 : fail(r);
}

int dirfd(DIR* dir) noexcept
{
	return dir->fd;
}

struct dirent* readdir(DIR* dir) noexcept
{
	const Hold hold(dir->lock);
	struct dirent* e = nullptr;
	const int r = read_entry(dir, e);
	if (r != 0) {
		errno = r;
	}
	return e;
}

void rewinddir(DIR* dir) noexcept
{
	go_to(dir, kStart);
}
void seekdir(DIR* dir, long place) noexcept
{
	go_to(dir, static_cast<uint64_t>(place));
}
long telldir(DIR* dir) noexcept
{
	const Hold hold(dir->lock);
	return static_cast<long>(dir->place);
}

int alphasort(const struct dirent** a, const struct dirent** b) noexcept
{
	return strcoll((*a)->d_name, (*b)->d_name);
}

int scandir(const char* path, struct dirent*** out, int (*select)(const struct dirent*),
            int (*by)(const struct dirent**, const struct dirent**)) noexcept
{
	DIR* const dir = opendir(path);
	if (dir == nullptr) {
		return -1;
	}
	struct dirent** list = nullptr;
	size_t count = 0, room = 0;
	int r = 0;
	for (;;) {
		struct dirent* e = nullptr;
		r = read_entry(dir, e);
		if (r != 0 || e == nullptr) {
			break;
		}
		if (select != nullptr && select(e) == 0) {
			continue;
		}
		if (count == room) {
			room = room == 0 ? 32 : room * 2;
			auto** const more =
			    static_cast<struct dirent**>(realloc(list, room * sizeof(struct dirent*)));
			if (more == nullptr) {
				r = ENOMEM;
				break;
			}
			list = more;
		}
		auto* const copy = static_cast<struct dirent*>(malloc(e->d_reclen));
		if (copy == nullptr) {
			r = ENOMEM;
			break;
		}
		memcpy(copy, e, e->d_reclen);
		list[count++] = copy;
	}
	(void)closedir(dir);
	if (r != 0) {
		while (count != 0) {
			free(list[--count]);
		}
		free(list);
		return fail(r);
	}
	if (by != nullptr && count != 0) {
		qsort_r(list, count, sizeof(struct dirent*), compare, reinterpret_cast<void*>(by));
	}
	*out = list;
	return static_cast<int>(count);
}

} // extern "C"
