// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The files that the registrar reads, writes and gives to others: the system's namespace, by the
// file protocol. Any thread may call; none may hold the registrar's lock.
#pragma once

#include <Entry.h>
#include <kaos/caller.hpp>
#include <kaos/fs/namespace.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace kaos::registrar {

inline constexpr uint32_t kRunFile = uint32_t{KAOS_FS_READ} | KAOS_FS_EXECUTE;

// A file that is open; closed at the end.
class OpenFile
{
  public:
	OpenFile() = default;
	~OpenFile() { close(); }
	OpenFile(const OpenFile&) = delete;
	OpenFile& operator=(const OpenFile&) = delete;
	OpenFile(OpenFile&& o) noexcept
	    : fid(std::exchange(o.fid, {})), info(o.info), names_(std::exchange(o.names_, nullptr))
	{
	}
	void close();

	fs::Fid fid;
	kaos_node_info info{};

  private:
	friend class Files;
	fs::Namespace* names_ = nullptr;
};

struct Exported { // the badge is whoever's has it to close
	kaos_handle_t badge = 0;
	uint32_t volume = 0;
};

class Files
{
  public:
	// `vfs`: slot 4. False: there is no file system, and every call says so.
	bool open(kaos_handle_t vfs);
	// The team's one namespace, if something else in it opens files too: a second one would give
	// out the same numbers.
	void share(fs::Namespace& names);
	bool there() const { return there_; }

	status_t open(std::string_view path, uint32_t rights, OpenFile& out, uint32_t flags = 0);
	// What the ref's capability opens. `entry`: with its rights and no more.
	status_t open(const entry_ref& ref, uint32_t rights, OpenFile& out);
	// With all the rights that the capability has: `out.info.rights`.
	status_t open_whole(const entry_ref& ref, OpenFile& out);
	// By the ref's numbers and its name: only for one who may have the file anyway.
	status_t open_by_numbers(const entry_ref& ref, uint32_t rights, OpenFile& out);
	status_t path_of(const OpenFile& file, std::string& out);
	// B_ENTRY_NOT_FOUND: it has none of that name; B_BAD_VALUE: more than `most` bytes.
	status_t attribute(const OpenFile& file, const char* name, size_t most, std::string& out,
	                   uint32_t* type = nullptr);
	status_t set_attribute(const OpenFile& file, const char* name, uint32_t type,
	                       std::string_view value);
	status_t remove_attribute(const OpenFile& file, const char* name);
	bool has_name(std::string_view path); // of anything
	status_t read(const OpenFile& file, uint64_t offset, size_t most, std::string& out);

	status_t read(std::string_view path, size_t most, std::string& out);
	// The new file takes the old one's name when it is whole. `synced`: and on the disk.
	status_t replace(std::string_view path, std::string_view data, bool synced);
	status_t make_directory(std::string_view path); // and those above it, but for the first
	std::vector<std::string> directories(std::string_view path); // the names in it, sorted
	std::vector<std::string> files(std::string_view path);
	std::vector<std::string> directories(const OpenFile& directory);
	std::vector<std::string> files(const OpenFile& directory);
	// What is in a directory by that name, and no link.
	status_t open_in(const OpenFile& directory, std::string_view name, uint32_t rights,
	                 OpenFile& out);
	status_t remove(std::string_view path); // a file, or a directory that is empty
	void remove_tree(std::string_view path);

	// With exactly `rights`. `make`: a directory, if it is not there.
	status_t give(std::string_view path, uint32_t rights, bool make, Exported& out);
	status_t give(const OpenFile& file, uint32_t rights, Exported& out);

	// The paths of the files beneath `directory` whose attribute `name` is `value`.
	std::vector<std::string> with_attribute(std::string_view directory, const char* name,
	                                        std::string_view value);

  private:
	status_t redeem(const entry_ref& ref, uint32_t rights, OpenFile& out);
	std::vector<std::string> names(const OpenFile& directory, uint8_t type);
	void remove_all(const Caller& c, fs::Fid directory, uint32_t depth);

	fs::Namespace own_;
	fs::Namespace* names_ = &own_;
	bool there_ = false;
};

} // namespace kaos::registrar
