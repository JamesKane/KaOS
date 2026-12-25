// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "private/storage.hpp"

#include "../app/transport/kernel.hpp"

#include <StorageDefs.h>
#include <cstring>

namespace BPrivate::Storage {

kaos::fs::Namespace* names()
{
	return storage_names();
}

kaos::Caller me()
{
#if defined(KAOS_STORAGE_FLAW_ONE_PAGE)
	// The control: the message page of the thread that came first, for all of them.
	static uint64* const first = message_words();
	return {.words = first, .support = storage_support()};
#else
	return {.words = message_words(), .support = storage_support()};
#endif
}

kaos::fs::Session* session(uint32 volume)
{
	kaos::fs::Namespace* const ns = names();
	return ns != nullptr ? ns->session(me(), volume) : nullptr;
}

status_t open(Fid from, const char* path, uint32 flags, uint32 rights, Fid& out,
              kaos_node_info* info)
{
	kaos::fs::Namespace* const ns = names();
	if (ns == nullptr || path == nullptr) {
		return ns == nullptr ? B_NO_INIT : B_BAD_VALUE;
	}
	return ns->open_at(me(), from, path, flags | kaos::fs::kOpenMost, rights, 0644, out, info);
}

status_t dup(Fid fid, Fid& out)
{
	return open(fid, "", 0, kAll, out);
}

status_t redeem(kaos_handle_t badge, uint32 volume, bool make, Fid& out, kaos_node_info* info)
{
	kaos::fs::Namespace* const ns = names();
	kaos::fs::Session* const s = session(volume);
	uint32 number = 0;
	if (s == nullptr || badge == 0) {
		return ns == nullptr ? B_NO_INIT : B_BAD_VALUE;
	}
	if (const status_t st = ns->take_number(me(), volume, number); st != B_OK) {
		return st;
	}
	const status_t st = s->redeem(me(), badge, number, 0, make, info);
	if (st != B_OK) {
		ns->give_number(volume, number);
		return st;
	}
	out = {.volume = volume, .number = number};
	return B_OK;
}

void close(Fid fid)
{
	if (kaos::fs::Namespace* const ns = names(); ns != nullptr && fid) {
		(void)ns->close(me(), fid);
	}
}

status_t stat(Fid fid, kaos_node_info& info)
{
	kaos::fs::Session* const s = session(fid.volume);
	return s == nullptr ? B_NO_INIT : s->stat(me(), fid.number, info);
}

void to_stat(const kaos_node_info& info, struct stat& st)
{
	std::memset(&st, 0, sizeof st);
	st.st_dev = dev_t(info.volume);
	st.st_ino = ino_t(info.ino);
	st.st_mode = mode_t(info.mode);
	st.st_nlink = decltype(st.st_nlink)(info.links);
	st.st_uid = uid_t(info.uid);
	st.st_gid = gid_t(info.gid);
	st.st_size = off_t(info.size);
	st.st_blksize = decltype(st.st_blksize)(info.io_size);
	st.st_blocks = decltype(st.st_blocks)(info.allocated / 512);
	const auto time = [](int64 ns, struct timespec& to) {
		to.tv_sec = time_t(ns / 1'000'000'000);
		to.tv_nsec = long(ns % 1'000'000'000);
		if (to.tv_nsec < 0) {
			to.tv_sec -= 1;
			to.tv_nsec += 1'000'000'000;
		}
	};
	time(info.accessed, st.st_atim);
	time(info.modified, st.st_mtim);
	time(info.changed, st.st_ctim);
}

status_t from_here(const char*& path, WholePath& text)
{
	if (path == nullptr || path[0] == 0) {
		return B_BAD_VALUE;
	}
	if (path[0] == '/') {
		return B_OK;
	}
	if (const status_t s = storage_working_directory(text, sizeof text); s != B_OK) {
		return s;
	}
	const size_t here = std::strlen(text), size = std::strlen(path);
	if (here + 1 + size >= sizeof text) {
		return B_NAME_TOO_LONG;
	}
	text[here] = '/';
	std::memcpy(text + here + 1, path, size + 1);
	path = text;
	return B_OK;
}

bool split(const char* path, char* directory, char* leaf)
{
	size_t size = path != nullptr ? std::strlen(path) : 0;
	while (size > 1 && path[size - 1] == '/') {
		size--; // `a/b/` is `a/b`
	}
	if (size == 0 || size >= B_PATH_NAME_LENGTH) {
		return false;
	}
	size_t at = size;
	while (at > 0 && path[at - 1] != '/') {
		at--;
	}
	const size_t name = size - at;
	if (name == 0 || name >= B_FILE_NAME_LENGTH || (name == 1 && path[at] == '.') ||
	    (name == 2 && path[at] == '.' && path[at + 1] == '.')) {
		return false;
	}
	// `/name` is in `/`; `name` is in the directory that the caller has.
	const size_t keep = at > 1 ? at - 1 : at;
	std::memcpy(directory, path, keep);
	directory[keep] = 0;
	std::memcpy(leaf, path + at, name);
	leaf[name] = 0;
	return true;
}

} // namespace BPrivate::Storage
