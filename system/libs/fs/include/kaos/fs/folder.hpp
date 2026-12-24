// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A directory on the volume with the system in which a server of `init`'s keeps files: the log and
// the crash reports (LLD-03.7). The volume comes late, or never, or goes while it is used. So
// nothing here waits long, and after any error the way is to close() and to open() once more. The
// service needs `uses vfs` in its table. One thread uses it.
#pragma once

#include <kaos/fs/namespace.hpp>
#include <optional>

namespace kaos::fs {

class Folder
{
  public:
	// `path` is absolute and stays. What is missing below its first part is made; the last part
	// with `mode`. `patience`: ns for a call or a request.
	Folder(const char* path, uint32_t mode, uint64_t patience)
	    : path_(path), mode_(mode), patience_(patience)
	{
	}
	~Folder() { service::close(vfs_); }
	Folder(const Folder&) = delete;
	Folder& operator=(const Folder&) = delete;

	// kEntryNotFound: there is no volume with that yet. kNotSupported: there never will be, for
	// `init` has no vfs that this service may use.
	status_t open(const Caller& me);
	bool is_open() const { return bool(dir_); }
	void close();

	// Its files, by their names alone.
	status_t open_file(const Caller& me, std::string_view name, uint32_t flags, uint32_t rights,
	                   uint32_t mode, Fid& out, kaos_node_info* info = nullptr);
	status_t close_file(const Caller& me, Fid f) { return ns_ ? ns_->close(me, f) : kIoError; }
	status_t write(const Caller& me, Fid f, uint64_t offset, std::span<const std::byte> all);
	status_t rename(const Caller& me, std::string_view from, std::string_view to);
	status_t remove(const Caller& me, std::string_view name);
	// each(name, ino), for whatever is in it. The names are of `room`, which holds 304 bytes at
	// least, and must not be changed by `each`; nor may the directory.
	template <class F> status_t list(const Caller& me, std::span<std::byte> room, F each)
	{
		for (uint64_t cookie = 0;;) {
			size_t done = 0;
			uint64_t next = 0;
			const status_t s = session().read_dir(me, dir_.number, cookie, room, done, next);
			if (s != 0) {
				return s;
			}
			for (size_t at = 0; at + sizeof(kaos_fs_dirent) <= done;) {
				kaos_fs_dirent e{};
				__builtin_memcpy(&e, room.data() + at, sizeof e);
				if (e.size < sizeof e + e.name_length || e.size > done - at) {
					return kIoError;
				}
				each(std::string_view(reinterpret_cast<const char*>(room.data()) + at + sizeof e,
				                      e.name_length),
				     e.ino);
				at += e.size;
			}
			if (next == 0 || done == 0) {
				return 0;
			}
			cookie = next;
		}
	}
	// Of the volume; the directory's and its files' fids are of this.
	Session& session() { return *session_; }

	static constexpr status_t kIoError = INT32_MIN + 1, kEntryNotFound = INT32_MIN + 0x6003,
	                          kDeviceFull = INT32_MIN + 0x6007, kNotSupported = INT32_MIN + 0x702B;

  private:
	const char* path_;
	uint32_t mode_;
	uint64_t patience_;
	kaos_handle_t vfs_ = 0;
	std::optional<Namespace> ns_;
	Fid dir_;
	Session* session_ = nullptr;
};

} // namespace kaos::fs
