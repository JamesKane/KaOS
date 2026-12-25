// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "paths.hpp"

namespace kaos::root {

namespace {

// status_t's values, which are errno's (LLD-10.1 §2.2).
constexpr status_t kBadValue = INT32_MIN + 5, kBusy = INT32_MIN + 14,
                   kPermissionDenied = INT32_MIN + 2, kFileExists = INT32_MIN + 0x6002,
                   kEntryNotFound = INT32_MIN + 0x6003, kNameTooLong = INT32_MIN + 0x6004,
                   kNotADirectory = INT32_MIN + 0x6005, kLinkLimit = INT32_MIN + 0x600C;

// The next name of `rest`, and what follows it; false: there is none.
bool next_name(std::string_view& rest, std::string_view& name)
{
	while (!rest.empty() && rest.front() == '/') {
		rest.remove_prefix(1);
	}
	size_t n = 0;
	while (n < rest.size() && rest[n] != '/') {
		n++;
	}
	name = rest;
	name.remove_suffix(rest.size() - n);
	rest.remove_prefix(n);
	return n != 0;
}

// A path that is put together; only `size` of its bytes are written.
struct Text { // NOLINT(cppcoreguidelines-pro-type-member-init)
	size_t size = 0;
	char at[KAOS_FS_PATH_MAX + 1];

	bool add(std::string_view s)
	{
		if (s.size() > KAOS_FS_PATH_MAX - size) {
			return false;
		}
		for (const char c : s) { // `s` may be a part of this text, further on
			at[size++] = c;
		}
		return true;
	}
	std::string_view view() const { return {at, size}; }
};

std::string_view without_slashes(std::string_view path)
{
	while (path.size() > 1 && path.back() == '/') {
		path.remove_suffix(1);
	}
	return path;
}

} // namespace

bool Paths::is_mount(std::string_view path) const
{
	std::string_view mount;
	for (uint32_t i = 0; ns_.mount_path(i, mount); i++) {
		if (mount == path) {
			return true;
		}
	}
	return false;
}

bool Paths::above_mount(std::string_view path) const
{
	std::string_view mount;
	for (uint32_t i = 0; ns_.mount_path(i, mount); i++) {
		if (mount.size() > path.size() && mount.starts_with(path) && mount[path.size()] == '/') {
			return true;
		}
	}
	return false;
}

status_t Paths::open(const Caller& me, const Base& from, std::string_view path, uint32_t flags,
                     uint32_t mode, Node& out)
{
	out = {};
	if (path.empty()) {
		return kEntryNotFound;
	}
	if (path.size() > KAOS_FS_PATH_MAX) {
		return kNameTooLong;
	}
	if (path.back() == '/' || path == "." || path == ".." || path.ends_with("/.") ||
	    path.ends_with("/..")) {
		flags = (flags & ~uint32_t{KAOS_FS_WALK_NO_FOLLOW}) | KAOS_FS_WALK_DIRECTORY;
	}
	Text text;
	if ((path.front() != '/' && from.path != nullptr && (!text.add(from.path) || !text.add("/"))) ||
	    !text.add(path)) {
		return kNameTooLong;
	}
	fs::Unmounted nowhere;
	// Each time around a mount is entered whose path came with `.` or `..` in it. Links are
	// counted by the servers for as long as a walk lasts, and here for all of them.
	for (uint32_t hop = 0; hop <= KAOS_FS_LINKS_MAX; hop++) {
		const status_t s = ns_.open_at(me, from.fid, text.view(), flags | fs::kOpenMost, kAllRights,
		                               mode, out.fid, &out.info, &nowhere);
		if (nowhere.size == 0) {
			return s;
		}
		// No mount begins that path. Name by name, for as long as it goes through directories
		// that are above mounts.
		std::string_view rest = nowhere.view(), name;
		size_t size = 0; // of out.path
		bool mounted = false;
		while (!mounted && next_name(rest, name)) {
			if (name == ".") {
				continue;
			}
			if (name == "..") {
				do {
					size -= size != 0 ? 1 : 0;
				} while (size != 0 && out.path[size] != '/');
				continue;
			}
			if (size + 1 + name.size() >= sizeof out.path) {
				return kEntryNotFound; // no mount has so long a path
			}
			out.path[size++] = '/';
			for (const char c : name) {
				out.path[size++] = c;
			}
			const std::string_view here(out.path, size);
			mounted = is_mount(here);
			if (!mounted && !above_mount(here)) {
				const bool make = (flags & (KAOS_FS_WALK_CREATE | KAOS_FS_WALK_MAKE_DIR)) != 0;
				std::string_view more;
				return make && !next_name(rest, more) ? kPermissionDenied : kEntryNotFound;
			}
		}
		if (!mounted) {
			if (size == 0) {
				out.path[size++] = '/';
			}
			out.path[size] = 0;
			if ((flags & (KAOS_FS_WALK_EXCL | KAOS_FS_WALK_MAKE_DIR)) != 0) {
				return kFileExists;
			}
			out.made = true;
			uint64_t hash = 0xcbf29ce484222325; // FNV-1a: one number for one path
			for (size_t i = 0; i < size; i++) {
				hash = (hash ^ uint8_t(out.path[i])) * 0x100000001b3;
			}
			out.info.ino = hash;
			out.info.mode = KAOS_MODE_DIR | 0555;
			out.info.links = 2;
			out.info.io_size = 4096;
			out.info.rights = KAOS_FS_READ;
			return 0;
		}
		text.size = 0;
		if (!text.add({out.path, size}) || !text.add(rest)) {
			return kNameTooLong;
		}
	}
	return kLinkLimit;
}

status_t Paths::split(const Caller& me, const Base& from, std::string_view path, Node& directory,
                      char (&name)[KAOS_FS_NAME_MAX + 1], bool& slash)
{
	if (path.empty()) {
		return kEntryNotFound;
	}
	const std::string_view whole = without_slashes(path);
	slash = whole.size() != path.size();
	size_t at = whole.size();
	while (at != 0 && whole[at - 1] != '/') {
		at--;
	}
	std::string_view last = whole;
	last.remove_prefix(at);
	if (last.empty()) {
		return kBusy;
	}
	if (last == "." || last == "..") {
		return kBadValue;
	}
	if (last.size() > KAOS_FS_NAME_MAX) {
		return kNameTooLong;
	}
	const std::string_view before =
	    at == 0 ? std::string_view(".") : std::string_view(whole.data(), at);
	if (const status_t s = open(me, from, before, KAOS_FS_WALK_DIRECTORY, 0, directory); s != 0) {
		return s;
	}
	size_t n = 0;
	for (const char c : last) {
		name[n++] = c;
	}
	name[n] = 0;
	return 0;
}

status_t Paths::path_of(const Caller& me, const Base& node, std::span<char> to, size_t& size)
{
	if (node.path == nullptr) {
		return ns_.path_of(me, node.fid, to, size);
	}
	const std::string_view path(node.path);
	if (path.size() >= to.size()) {
		return kNameTooLong;
	}
	__builtin_memcpy(to.data(), path.data(), path.size());
	to[path.size()] = 0;
	size = path.size();
	return 0;
}

status_t Paths::real(const Caller& me, const Base& from, std::string_view path, std::span<char> to,
                     size_t& size)
{
	Text now;
	Base base = from;
	if (path.empty() || !now.add(path)) {
		return path.empty() ? kEntryNotFound : kNameTooLong;
	}
	bool directory = false; // a slash came after it: it is to be one
	for (uint32_t links = 0; links <= KAOS_FS_LINKS_MAX; links++) {
		Node node;
		status_t s = open(me, base, now.view(), KAOS_FS_WALK_NO_FOLLOW, 0, node);
		if (s != 0) {
			return s;
		}
		const Base found{.fid = node.fid, .path = node.is_names() ? node.path : nullptr};
		if (node.is_dir()) {
			s = path_of(me, found, to, size);
			(void)ns_.close(me, node.fid);
			return s;
		}
		char target[KAOS_FS_PATH_MAX + 1];
		size_t length = 0;
		if (node.is_link()) {
			fs::Session* const session = ns_.session(me, node.fid.volume);
			s = session != nullptr ? session->read_link(me, node.fid.number, target, length)
			                       : kEntryNotFound;
		}
		(void)ns_.close(me, node.fid);
		if (s != 0) {
			return s;
		}
		if (directory && !node.is_link()) {
			return kNotADirectory;
		}
		// A file can have several names: the one that was asked for is its directory's path and
		// the name, and not what the server finds.
		Node above;
		char name[KAOS_FS_NAME_MAX + 1];
		bool slash = false;
		s = split(me, base, now.view(), above, name, slash);
		if (s != 0) {
			return s;
		}
		s = path_of(me, {.fid = above.fid, .path = above.is_names() ? above.path : nullptr}, to,
		            size);
		if (above.fid) {
			(void)ns_.close(me, above.fid);
		}
		if (s != 0) {
			return s;
		}
		directory = directory || slash;
		const std::string_view last = node.is_link() ? std::string_view(target, length) : name;
		now.size = 0;
		if ((last.empty() || last.front() != '/') &&
		    (!now.add({to.data(), size}) || (size != 1 && !now.add("/")))) {
			return kNameTooLong;
		}
		if (!now.add(last)) {
			return kNameTooLong;
		}
		if (!node.is_link()) {
			if (now.size >= to.size()) {
				return kNameTooLong;
			}
			__builtin_memcpy(to.data(), now.at, now.size);
			to[now.size] = 0;
			size = now.size;
			return 0;
		}
		base = {}; // the text is absolute from here on
	}
	return kLinkLimit;
}

bool Paths::name_in(const char* directory, uint32_t n, char (&name)[KAOS_FS_NAME_MAX + 1]) const
{
	std::string_view above(directory);
	if (above == "/") {
		above = {};
	}
	const auto name_of = [&](uint32_t i, std::string_view& out) { // of the i-th mount, in here
		std::string_view mount;
		if (!ns_.mount_path(i, mount)) {
			return false;
		}
		out = {};
		if (mount.size() > above.size() + 1 && mount.starts_with(above) &&
		    mount[above.size()] == '/') {
			mount.remove_prefix(above.size());
			(void)next_name(mount, out);
		}
		return true;
	};
	std::string_view found, earlier;
	for (uint32_t i = 0; name_of(i, found); i++) {
		bool known = found.empty();
		for (uint32_t k = 0; k < i && !known; k++) {
			known = name_of(k, earlier) && earlier == found;
		}
		if (!known && n-- == 0) {
			__builtin_memcpy(name, found.data(), found.size());
			name[found.size()] = 0;
			return true;
		}
	}
	return false;
}

} // namespace kaos::root
