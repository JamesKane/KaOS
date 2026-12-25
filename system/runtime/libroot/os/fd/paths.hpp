// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// From a path to a node (LLD-10.1 §4.3): what the file system's namespace does not know, which is
// the directories that are only above mounts. `/` of a confined program is one: no server is
// behind it. Nothing here knows libroot, so the host tests it.
#pragma once

#include <kaos/fs/namespace.hpp>

namespace kaos::root {

using fs::status_t;

// A walk's result: a fid, or the path of a namespace directory.
struct Node {
	fs::Fid fid;
	kaos_node_info info{};
	bool made = false; // of a namespace directory: nothing was opened
	char path[256]{};  // its absolute path, with a NUL
	bool is_names() const { return made; }
	uint32_t type() const { return info.mode & KAOS_MODE_TYPE; }
	bool is_dir() const { return type() == KAOS_MODE_DIR; }
	bool is_link() const { return type() == KAOS_MODE_LINK; }
};

// Where a relative path begins.
struct Base {
	fs::Fid fid;
	const char* path = nullptr; // a namespace directory's
};

// All that a program may have of a node. What an open file may do is libroot's to keep.
inline constexpr uint32_t kAllRights = KAOS_FS_RIGHTS & ~uint32_t{KAOS_FS_APPEND_ONLY};

class Paths
{
  public:
	explicit Paths(fs::Namespace& ns) : ns_(ns) {}

	// `flags`: KAOS_FS_WALK_*. The node has as many rights as the way there has. A slash at the
	// path's end asks for a directory and follows a link, as in POSIX.
	status_t open(const Caller& me, const Base& from, std::string_view path, uint32_t flags,
	              uint32_t mode, Node& out);
	// The directory of the path's last name, and that name with a NUL. `slash`: one came after it.
	// kBadValue: the name is `.` or `..`. kBusy: there is no name, the path is the root.
	status_t split(const Caller& me, const Base& from, std::string_view path, Node& directory,
	               char (&name)[KAOS_FS_NAME_MAX + 1], bool& slash);
	// The node's path without a link in it.
	status_t path_of(const Caller& me, const Base& node, std::span<char> to, size_t& size);
	// `path` with every link on its way followed: realpath().
	status_t real(const Caller& me, const Base& from, std::string_view path, std::span<char> to,
	              size_t& size);
	// The n-th name in a namespace directory; false: there are fewer.
	bool name_in(const char* directory, uint32_t n, char (&name)[KAOS_FS_NAME_MAX + 1]) const;

  private:
	bool is_mount(std::string_view path) const;
	bool above_mount(std::string_view path) const;

	fs::Namespace& ns_;
};

} // namespace kaos::root
