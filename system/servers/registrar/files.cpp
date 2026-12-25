// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "files.hpp"

#include "../../kits/app/message/caps.hpp"
#include "server.hpp"

#include <algorithm>
#include <cstring>

namespace kaos::registrar {

namespace {

constexpr uint32_t kOwn = uint32_t{KAOS_FS_READ} | KAOS_FS_WRITE | KAOS_FS_READ_ATTR |
                          KAOS_FS_CREATE | KAOS_FS_DELETE | KAOS_FS_RENAME;
constexpr uint32_t kDepthMax = 64;
constexpr size_t kFoundMax = 256, kPiece = 16384;

// The records of a directory or a query, each with its name.
template <class F> void each_record(const std::vector<std::byte>& piece, size_t size, F&& visit)
{
	for (size_t at = 0; at + sizeof(kaos_fs_dirent) <= size;) {
		kaos_fs_dirent e{};
		std::memcpy(&e, piece.data() + at, sizeof e);
		if (e.size < sizeof e + e.name_length || at + e.size > size) {
			return; // the server does not hold to the protocol
		}
		visit(
		    e,
		    std::string(reinterpret_cast<const char*>(piece.data()) + at + sizeof e, e.name_length),
		    piece.data() + at + e.size);
		at += e.size;
	}
}

} // namespace

void OpenFile::close()
{
	if (names_ != nullptr && fid) {
		(void)names_->close(me(), fid);
	}
	fid = {};
}

bool Files::open(kaos_handle_t vfs)
{
	own_.set_vfs(vfs);
	there_ = vfs != 0 && own_.load(me()) == B_OK;
	return there_;
}
void Files::share(fs::Namespace& names)
{
	names_ = &names;
	there_ = true;
}

status_t Files::open(std::string_view path, uint32_t rights, OpenFile& out, uint32_t flags)
{
	out.close();
	out.names_ = names_;
	return there_ ? names_->open(me(), path, flags, rights, 0644, out.fid, &out.info)
	              : status_t{B_ENTRY_NOT_FOUND};
}

status_t Files::open(const entry_ref& ref, uint32_t rights, OpenFile& out)
{
	return redeem(ref, rights | KAOS_FS_EXPORT, out);
}
status_t Files::open_whole(const entry_ref& ref, OpenFile& out)
{
	return redeem(ref, 0, out);
}

// `rights` 0: what it has.
status_t Files::redeem(const entry_ref& ref, uint32_t rights, OpenFile& out)
{
	out.close();
	out.names_ = names_;
	const Caller c = me();
	fs::Session* const s = there_ ? names_->session(c, uint32_t(ref.device)) : nullptr;
	if (s == nullptr || ref.cap == nullptr || ref.cap->handle() == 0) {
		return s == nullptr ? B_ENTRY_NOT_FOUND : B_NOT_ALLOWED;
	}
	fs::Fid fid{.volume = uint32_t(ref.device), .number = 0};
	if (const status_t r = names_->take_number(c, fid.volume, fid.number); r != B_OK) {
		return r;
	}
	const status_t r = s->redeem(c, ref.cap->handle(), fid.number, rights, false, &out.info);
	if (r != B_OK) {
		names_->give_number(fid.volume, fid.number);
		return r;
	}
	out.fid = fid;
	return B_OK;
}

status_t Files::open_by_numbers(const entry_ref& ref, uint32_t rights, OpenFile& out)
{
	out.close();
	out.names_ = names_;
	const Caller c = me();
	fs::Session* const s = there_ ? names_->session(c, uint32_t(ref.device)) : nullptr;
	if (s == nullptr || ref.name == nullptr) {
		return B_ENTRY_NOT_FOUND;
	}
	OpenFile directory;
	directory.names_ = names_;
	fs::Fid fid{.volume = uint32_t(ref.device), .number = 0};
	if (const status_t r = names_->take_number(c, fid.volume, fid.number); r != B_OK) {
		return r;
	}
	if (const status_t r = s->by_id(c, uint64_t(ref.directory), fid.number, KAOS_FS_READ | rights);
	    r != B_OK) {
		names_->give_number(fid.volume, fid.number);
		return r;
	}
	directory.fid = fid;
	return names_->open_at(c, directory.fid, ref.name, 0, rights, 0, out.fid, &out.info);
}

status_t Files::path_of(const OpenFile& file, std::string& out)
{
	const Caller c = me();
	char text[KAOS_FS_PATH_MAX + 1];
	size_t size = 0;
	status_t r = names_->path_of(c, file.fid, text, size);
	if (r != B_OK) {
		// From a ref: what opened it leads no further up. The registrar may look by the number.
		fs::Session* const s = names_->session(c, file.fid.volume);
		OpenFile same;
		same.names_ = names_;
		fs::Fid fid{.volume = file.fid.volume, .number = 0};
		if (s == nullptr || names_->take_number(c, fid.volume, fid.number) != B_OK) {
			return r;
		}
		r = s->by_id(c, file.info.ino, fid.number, KAOS_FS_READ);
		if (r != B_OK) {
			names_->give_number(fid.volume, fid.number);
			return r;
		}
		same.fid = fid;
		// The volume with the system has its directories in `/`: there it has its usual name.
		bool cut = false;
		text[0] = '/';
		if (s->path(c, same.fid.number, std::span(text).subspan(1), size, cut) == B_OK && !cut) {
			OpenFile usual;
			if (open({text, ++size}, 0, usual, KAOS_FS_WALK_NO_FOLLOW) == B_OK &&
			    usual.fid.volume == fid.volume && usual.info.ino == file.info.ino) {
				out.assign(text, size);
				return B_OK;
			}
		}
		r = names_->path_of(c, same.fid, text, size);
	}
	if (r == B_OK) {
		out.assign(text, size);
	}
	return r;
}

status_t Files::attribute(const OpenFile& file, const char* name, size_t most, std::string& out,
                          uint32_t* is)
{
	const Caller c = me();
	fs::Session* const s = names_->session(c, file.fid.volume);
	out.clear();
	uint32_t type = 0;
	uint64_t size = 0;
	if (s == nullptr) {
		return B_ENTRY_NOT_FOUND;
	}
	if (const status_t r = s->attr_info(c, file.fid.number, name, type, size);
	    r != B_OK || size > most) {
		return r != B_OK ? r : status_t{B_BAD_VALUE};
	}
	out.resize(size);
	size_t done = 0;
	const status_t r = size == 0
	                       ? B_OK
	                       : s->attr_read(c, file.fid.number, name, 0,
	                                      std::as_writable_bytes(std::span(out)), done, type, size);
	out.resize(r == B_OK ? done : 0);
	if (is != nullptr) {
		*is = type;
	}
	return r;
}

status_t Files::set_attribute(const OpenFile& file, const char* name, uint32_t type,
                              std::string_view value)
{
	const Caller c = me();
	fs::Session* const s = names_->session(c, file.fid.volume);
	return s != nullptr ? s->attr_write(c, file.fid.number, name, type, 0,
	                                    std::as_bytes(std::span(value)), true)
	                    : status_t{B_ENTRY_NOT_FOUND};
}

status_t Files::remove_attribute(const OpenFile& file, const char* name)
{
	const Caller c = me();
	fs::Session* const s = names_->session(c, file.fid.volume);
	return s != nullptr ? s->attr_remove(c, file.fid.number, name) : status_t{B_ENTRY_NOT_FOUND};
}

status_t Files::open_in(const OpenFile& directory, std::string_view name, uint32_t rights,
                        OpenFile& out)
{
	out.close();
	out.names_ = names_;
	if (name.empty() || name == ".." || name.find('/') != std::string_view::npos) {
		return B_BAD_VALUE;
	}
	return names_->open_at(me(), directory.fid, name, KAOS_FS_WALK_NO_FOLLOW, rights, 0, out.fid,
	                       &out.info);
}

status_t Files::remove(std::string_view path)
{
	const Caller c = me();
	const size_t slash = path.rfind('/');
	OpenFile above;
	if (const status_t r =
	        open(path.substr(0, slash), kOwn, above, uint32_t{KAOS_FS_WALK_DIRECTORY});
	    r != B_OK) {
		return r;
	}
	fs::Session* const s = names_->session(c, above.fid.volume);
	return s != nullptr ? s->remove(c, above.fid.number, path.substr(slash + 1), 0, 0)
	                    : status_t{B_ENTRY_NOT_FOUND};
}

bool Files::has_name(std::string_view path)
{
	OpenFile f;
	return open(path, 0, f, KAOS_FS_WALK_NO_FOLLOW) == B_OK;
}

status_t Files::read(const OpenFile& file, uint64_t offset, size_t most, std::string& out)
{
	const Caller c = me();
	fs::Session* const s = names_->session(c, file.fid.volume);
	out.resize(most);
	size_t have = 0;
	while (s != nullptr && have < most) {
		size_t done = 0;
		const status_t r = s->read(c, file.fid.number, offset + have,
		                           std::as_writable_bytes(std::span(out)).subspan(have), done);
		if (r != B_OK) {
			out.clear();
			return r;
		}
		if (done == 0) {
			break;
		}
		have += done;
	}
	out.resize(have);
	return s != nullptr ? B_OK : B_ENTRY_NOT_FOUND;
}

status_t Files::read(std::string_view path, size_t most, std::string& out)
{
	OpenFile f;
	const status_t r = open(path, KAOS_FS_READ, f);
	return r != B_OK            ? r
	       : f.info.size > most ? status_t{B_BAD_VALUE}
	                            : read(f, 0, size_t(f.info.size), out);
}

status_t Files::replace(std::string_view path, std::string_view data, bool synced)
{
	const Caller c = me();
	const size_t slash = path.rfind('/');
	const std::string_view leaf = path.substr(slash + 1);
	const std::string fresh = std::string(leaf) + ".new";
	OpenFile directory, file;
	if (const status_t r = make_directory(path.substr(0, slash)); r != B_OK) {
		return r;
	}
	if (const status_t r =
	        open(path.substr(0, slash), kOwn, directory, uint32_t{KAOS_FS_WALK_DIRECTORY});
	    r != B_OK) {
		return r;
	}
	file.names_ = names_;
	status_t r = names_->open_at(c, directory.fid, fresh,
	                             uint32_t{KAOS_FS_WALK_CREATE} | KAOS_FS_WALK_TRUNCATE |
	                                 KAOS_FS_WALK_NO_FOLLOW,
	                             uint32_t{KAOS_FS_READ} | KAOS_FS_WRITE, 0600, file.fid, nullptr);
	if (r != B_OK) {
		return r;
	}
	fs::Session* const s = names_->session(c, file.fid.volume);
	for (size_t at = 0; r == B_OK && at < data.size();) {
		size_t done = 0;
		r = s->write(c, file.fid.number, at, std::as_bytes(std::span(data)).subspan(at), done);
		r = r == B_OK && done == 0 ? status_t{B_IO_ERROR} : r;
		at += done;
	}
	if (r == B_OK && synced) {
		r = s->sync(c, file.fid.number, false);
	}
	if (r == B_OK) {
		r = s->rename(c, directory.fid.number, fresh, directory.fid.number, leaf, 0);
	}
	return r == B_OK && synced ? s->sync(c, directory.fid.number, false) : r;
}

status_t Files::make_directory(std::string_view path)
{
	// The first part is the volume's, or `/` has it not: only what is below it is made.
	for (size_t end = path.find('/', 1); end != std::string_view::npos;) {
		end = path.find('/', end + 1);
		OpenFile f;
		status_t r = open(path.substr(0, end), KAOS_FS_READ, f, KAOS_FS_WALK_DIRECTORY);
		if (r == B_ENTRY_NOT_FOUND) {
			r = open(path.substr(0, end), KAOS_FS_READ, f,
			         uint32_t{KAOS_FS_WALK_CREATE} | KAOS_FS_WALK_MAKE_DIR);
		}
		if (r != B_OK) {
			return r;
		}
	}
	return B_OK;
}

std::vector<std::string> Files::directories(std::string_view path)
{
	OpenFile f;
	return open(path, KAOS_FS_READ, f, KAOS_FS_WALK_DIRECTORY) == B_OK ? directories(f)
	                                                                   : std::vector<std::string>();
}
std::vector<std::string> Files::files(std::string_view path)
{
	OpenFile f;
	return open(path, KAOS_FS_READ, f, KAOS_FS_WALK_DIRECTORY) == B_OK ? files(f)
	                                                                   : std::vector<std::string>();
}
std::vector<std::string> Files::directories(const OpenFile& directory)
{
	return names(directory, 4); // DT_DIR
}
std::vector<std::string> Files::files(const OpenFile& directory)
{
	return names(directory, 8); // DT_REG
}

std::vector<std::string> Files::names(const OpenFile& f, uint8_t type)
{
	std::vector<std::string> out;
	const Caller c = me();
	fs::Session* const s = names_->session(c, f.fid.volume);
	std::vector<std::byte> piece(kPiece);
	uint64_t cookie = 0;
	do {
		size_t size = 0;
		if (s == nullptr || s->read_dir(c, f.fid.number, cookie, piece, size, cookie) != B_OK) {
			break;
		}
		each_record(piece, size, [&](const kaos_fs_dirent& e, std::string name, const std::byte*) {
			if (e.type == type && name != "." && name != "..") {
				out.push_back(std::move(name));
			}
		});
	} while (cookie != 0);
	std::ranges::sort(out);
	return out;
}

void Files::remove_all(const Caller& c, fs::Fid directory, uint32_t depth)
{
	fs::Session* const s = names_->session(c, directory.volume);
	std::vector<std::byte> piece(kPiece);
	bool removed = true;
	while (s != nullptr && removed && depth != 0) { // the names move up as others go
		removed = false;
		size_t size = 0;
		uint64_t next = 0;
		if (s->read_dir(c, directory.number, 0, piece, size, next) != B_OK) {
			return;
		}
		each_record(
		    piece, size, [&](const kaos_fs_dirent&, const std::string& name, const std::byte*) {
			    if (name == "." || name == "..") {
				    return;
			    }
			    status_t r = s->remove(c, directory.number, name, 0, 0);
			    if (r != B_OK) {
				    OpenFile below;
				    below.names_ = names_;
				    if (names_->open_at(c, directory, name,
					                    uint32_t{KAOS_FS_WALK_DIRECTORY} | KAOS_FS_WALK_NO_FOLLOW,
					                    kOwn, 0, below.fid) == B_OK) {
					    remove_all(c, below.fid, depth - 1);
					    below.close();
					    r = s->remove(c, directory.number, name, 0, 0);
				    }
			    }
			    removed = removed || r == B_OK;
		    });
	}
}

void Files::remove_tree(std::string_view path)
{
	const Caller c = me();
	const size_t slash = path.rfind('/');
	OpenFile above, f;
	if (open(path.substr(0, slash), kOwn, above, uint32_t{KAOS_FS_WALK_DIRECTORY}) != B_OK ||
	    open(path, kOwn, f, uint32_t{KAOS_FS_WALK_DIRECTORY} | KAOS_FS_WALK_NO_FOLLOW) != B_OK) {
		return;
	}
	remove_all(c, f.fid, kDepthMax);
	f.close();
	if (fs::Session* const s = names_->session(c, above.fid.volume); s != nullptr) {
		(void)s->remove(c, above.fid.number, path.substr(slash + 1), KAOS_FS_REMOVE_ONLY_DIR, 0);
	}
}

status_t Files::give(const OpenFile& file, uint32_t rights, Exported& out)
{
	const Caller c = me();
	fs::Session* const s = names_->session(c, file.fid.volume);
	out.volume = file.fid.volume;
	return s != nullptr ? s->export_node(c, file.fid.number, rights, out.badge)
	                    : status_t{B_ENTRY_NOT_FOUND};
}

status_t Files::give(std::string_view path, uint32_t rights, bool make, Exported& out)
{
	OpenFile f;
	status_t r = open(path, rights | KAOS_FS_EXPORT, f);
	if (r == B_ENTRY_NOT_FOUND && make && make_directory(path) == B_OK) {
		r = open(path, rights | KAOS_FS_EXPORT, f);
	}
	return r == B_OK ? give(f, rights, out) : r;
}

std::vector<std::string> Files::with_attribute(std::string_view directory, const char* name,
                                               std::string_view value)
{
	std::vector<std::string> out;
	const Caller c = me();
	OpenFile f;
	if (open(directory, uint32_t{KAOS_FS_READ} | KAOS_FS_QUERY, f, KAOS_FS_WALK_DIRECTORY) !=
	    B_OK) {
		return out;
	}
	fs::Session* const s = names_->session(c, f.fid.volume);
	const std::string text = std::string(name) + "==\"" + std::string(value) + "\"";
	fs::Query q;
	if (s == nullptr) {
		return out;
	}
	status_t r = s->query(c, f.fid.number, text, 0, 0, q);
	if (r != B_OK) { // a volume without that index
		r = s->query(c, f.fid.number, text, KAOS_FS_QUERY_SCAN, 0, q);
	}
	std::vector<std::byte> piece(kPiece);
	bool end = r != B_OK;
	while (!end && out.size() < kFoundMax) {
		size_t size = 0;
		if (s->query_next(c, q.number, piece, size, end) != B_OK) {
			break;
		}
		each_record(piece, size,
		            [&](const kaos_fs_dirent& e, const std::string&, const std::byte* behind) {
			            uint64_t token = 0;
			            std::memcpy(&token, behind - 8, 8);
			            OpenFile found;
			            found.names_ = names_;
			            fs::Fid fid{.volume = f.fid.volume, .number = 0};
			            if (names_->take_number(c, fid.volume, fid.number) != B_OK) {
				            return;
			            }
			            if (s->redeem_token(c, q.number, e.ino, token, fid.number, KAOS_FS_READ,
						                    &found.info) != B_OK) {
				            names_->give_number(fid.volume, fid.number);
				            return;
			            }
			            found.fid = fid;
			            if (std::string path; path_of(found, path) == B_OK) {
				            out.push_back(std::move(path));
			            }
		            });
	}
	if (r == B_OK) { // at its end too: the server keeps it for its tokens
		(void)s->query_close(c, q.number);
	}
	return out;
}

} // namespace kaos::registrar
