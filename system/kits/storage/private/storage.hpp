// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the Storage Kit's classes stand on (HLD-06 §5.2): the team's one namespace of LLD-06.2,
// the calling thread as that library wants it, and the three things that the kit asks of the
// system beneath it. On KaOS those come from the startup block; the host's tests have their own.
#pragma once

#include <StorageDefs.h>
#include <SupportDefs.h>
#include <kaos/fs/namespace.hpp>
#include <sys/stat.h>

namespace BPrivate {

// The team's one namespace, and the support page. Null: there is no file system.
kaos::fs::Namespace* storage_names();
const kaos_support_page* storage_support();
// The path of libroot's working directory, with its 0.
status_t storage_working_directory(char* path, size_t size);

// What the classes have behind their one pointer (LLD-11.1 §4.2).
struct NodeData {
	uint32 volume = 0, fid = 0;
	status_t status = B_NO_INIT;
	uint32 mode = 0; // of the node, when it was opened
	uint64 attr_cookie = 0;
	bool attr_end = false;
	// A directory's: where it is, and entries that were read and not yet given.
	bool dir_end = false;
	uint64 dir_cookie = 0;
	uint8* piece = nullptr;
	uint32 piece_at = 0, piece_size = 0;
	// A file's.
	uint32 open_mode = 0;
	off_t position = 0;
};
class Cap;
struct EntryData {
	uint32 volume = 0, dir = 0;
	char* name = nullptr;
	status_t status = B_NO_INIT;
	Cap* cap = nullptr;   // an entry from a ref: what opens it, and no directory
	uint64 directory = 0; // and the ref's number of it
};
struct PathData {
	char* name = nullptr;
	status_t status = B_NO_INIT;
};

namespace Storage {

using kaos::fs::Fid;

inline constexpr uint32 kAll = KAOS_FS_RIGHTS & ~uint32{KAOS_FS_APPEND_ONLY};
// What a ref carries on: all but the rights over a directory's other names.
inline constexpr uint32 kRefRights = KAOS_FS_READ | KAOS_FS_WRITE | KAOS_FS_READ_ATTR |
                                     KAOS_FS_WRITE_ATTR | KAOS_FS_WATCH | KAOS_FS_EXPORT |
                                     KAOS_FS_QUERY | KAOS_FS_EXECUTE;

kaos::fs::Namespace* names(); // null: no file system
kaos::Caller me();
kaos::fs::Session* session(uint32 volume);

// With as many of `rights` as the way there has. `from` may be none for an absolute path.
status_t open(Fid from, const char* path, uint32 flags, uint32 rights, Fid& out,
              kaos_node_info* info = nullptr);
status_t dup(Fid fid, Fid& out);
// A fid from an export's badge on `volume`.
status_t redeem(kaos_handle_t badge, uint32 volume, bool make, Fid& out, kaos_node_info* info);
void close(Fid fid);
status_t stat(Fid fid, kaos_node_info& info);
void to_stat(const kaos_node_info& info, struct stat& st);

using WholePath = char[B_PATH_NAME_LENGTH];
// Makes a relative path an absolute one, in `text`: it begins at the working directory. It is
// text, so a directory that is moved meanwhile is not followed; a BDirectory is.
status_t from_here(const char*& path, WholePath& text);

// A path in two: the directory's part, which may be empty, and the last name. False: there is
// no name, or it is `.` or `..`, or too long. `directory`: B_PATH_NAME_LENGTH bytes; `leaf`:
// B_FILE_NAME_LENGTH.
bool split(const char* path, char* directory, char* leaf);

} // namespace Storage
} // namespace BPrivate
