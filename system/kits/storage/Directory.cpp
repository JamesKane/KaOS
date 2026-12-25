// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BDirectory: a directory's fid; its entries by READDIR (HLD-06 §5.2).
#include "private/storage.hpp"

#include <Directory.h>
#include <Entry.h>
#include <File.h>
#include <Path.h>
#include <SymLink.h>
#include <cstdlib>
#include <cstring>

using namespace BPrivate::Storage;

namespace {

constexpr uint32 kPiece = 4096;

bool dots(const char* name)
{
	return std::strcmp(name, ".") == 0 || std::strcmp(name, "..") == 0;
}

} // namespace

BEntryList::BEntryList() = default;
BEntryList::~BEntryList() = default;

BDirectory::BDirectory() = default;
BDirectory::BDirectory(const entry_ref* ref)
{
	(void)SetTo(ref);
}
BDirectory::BDirectory(const node_ref* ref)
{
	(void)SetTo(ref);
}
BDirectory::BDirectory(const BEntry* entry)
{
	(void)SetTo(entry);
}
BDirectory::BDirectory(const char* path)
{
	(void)SetTo(path);
}
BDirectory::BDirectory(const BDirectory* dir, const char* path)
{
	(void)SetTo(dir, path);
}
// A new fid of the same directory, at its start.
BDirectory::BDirectory(const BDirectory& dir)
    : BNode(dir), BEntryList() // NOLINT(bugprone-copy-constructor-init): a list has no state
{
}
BDirectory::~BDirectory() = default;

BDirectory& BDirectory::operator=(const BDirectory& dir)
{
	if (this != &dir) {
		BNode::operator=(dir);
	}
	return *this;
}

status_t BDirectory::opened()
{
	fData->dir_cookie = 0;
	fData->dir_end = false;
	fData->piece_at = fData->piece_size = 0;
	return (fData->mode & KAOS_MODE_TYPE) == KAOS_MODE_DIR ? B_OK : B_NOT_A_DIRECTORY;
}
uint32 BDirectory::rights_wanted() const
{
	return kAll;
}
uint32 BDirectory::walk_flags() const
{
	return 0; // a link to a directory is that directory
}

status_t BDirectory::GetEntry(BEntry* entry) const
{
	if (InitCheck() != B_OK || entry == nullptr) {
		return InitCheck() != B_OK ? InitCheck() : B_BAD_VALUE;
	}
	char text[B_PATH_NAME_LENGTH];
	size_t size = 0;
	const status_t s = names()->path_of(me(), {fData->volume, fData->fid}, text, size);
	return s == B_OK ? entry->SetTo(text) : s;
}

bool BDirectory::IsRootDirectory() const
{
	kaos_node_info info{};
	kaos_fs_info volume{};
	return InitCheck() == B_OK && stat({fData->volume, fData->fid}, info) == B_OK &&
	       session(fData->volume)->info(me(), volume) == B_OK && volume.root == info.ino;
}

status_t BDirectory::FindEntry(const char* path, BEntry* entry, bool traverse) const
{
	if (InitCheck() != B_OK || entry == nullptr) {
		return InitCheck() != B_OK ? InitCheck() : B_BAD_VALUE;
	}
	const status_t s = entry->SetTo(this, path, traverse);
	if (s == B_OK && !entry->Exists()) {
		entry->Unset();
		return B_ENTRY_NOT_FOUND;
	}
	return s;
}

bool BDirectory::Contains(const char* path, int32 node_flags) const
{
	BEntry entry;
	const auto flags = uint32(node_flags);
	if (FindEntry(path, &entry) != B_OK) {
		return false;
	}
	return ((flags & B_FILE_NODE) != 0 && entry.IsFile()) ||
	       ((flags & B_DIRECTORY_NODE) != 0 && entry.IsDirectory()) ||
	       ((flags & B_SYMLINK_NODE) != 0 && entry.IsSymLink());
}

bool BDirectory::Contains(const BEntry* entry, int32 node_flags) const
{
	BEntry mine;
	BPath here, there;
	const auto flags = uint32(node_flags);
	if (entry == nullptr || !entry->Exists() || GetEntry(&mine) != B_OK ||
	    mine.GetPath(&here) != B_OK || entry->GetPath(&there) != B_OK) {
		return false;
	}
	const size_t n = std::strlen(here.Path());
	const bool inside = std::strncmp(here.Path(), there.Path(), n) == 0 &&
	                    (n == 1 || there.Path()[n] == '/' || there.Path()[n] == 0);
	return inside && (((flags & B_FILE_NODE) != 0 && entry->IsFile()) ||
	                  ((flags & B_DIRECTORY_NODE) != 0 && entry->IsDirectory()) ||
	                  ((flags & B_SYMLINK_NODE) != 0 && entry->IsSymLink()));
}

// The next name, `.` and `..` too. B_ENTRY_NOT_FOUND at the end.
status_t BDirectory::next_name(char* name, uint64* node)
{
	if (InitCheck() != B_OK) {
		return InitCheck();
	}
	if (fData->piece_at >= fData->piece_size) {
		if (fData->dir_end) {
			return B_ENTRY_NOT_FOUND;
		}
		if (fData->piece == nullptr) {
			fData->piece = static_cast<uint8*>(std::malloc(kPiece));
			if (fData->piece == nullptr) {
				return B_NO_MEMORY;
			}
		}
		size_t done = 0;
		uint64 next = 0;
		const status_t s =
		    session(fData->volume)
		        ->read_dir(me(), fData->fid, fData->dir_cookie,
				           {reinterpret_cast<std::byte*>(fData->piece), kPiece}, done, next);
		if (s != B_OK) {
			return s;
		}
		fData->piece_at = 0;
		fData->piece_size = uint32(done);
		fData->dir_cookie = next;
		fData->dir_end = next == 0 || done == 0;
		if (done == 0) {
			return B_ENTRY_NOT_FOUND;
		}
	}
	kaos_fs_dirent e{};
	std::memcpy(&e, fData->piece + fData->piece_at, sizeof e);
	if (e.size < sizeof e + e.name_length || fData->piece_at + e.size > fData->piece_size) {
		fData->dir_end = true; // the server does not hold to the protocol
		fData->piece_size = 0;
		return B_IO_ERROR;
	}
	std::memcpy(name, fData->piece + fData->piece_at + sizeof e, e.name_length);
	name[e.name_length] = 0;
	if (node != nullptr) {
		*node = e.ino;
	}
	fData->piece_at += e.size;
	return B_OK;
}

status_t BDirectory::GetNextEntry(BEntry* entry, bool traverse)
{
	char name[B_FILE_NAME_LENGTH];
	if (entry == nullptr) {
		return B_BAD_VALUE;
	}
	for (;;) {
		if (const status_t s = next_name(name, nullptr); s != B_OK) {
			return s;
		}
		if (!dots(name)) {
			return entry->SetTo(this, name, traverse);
		}
	}
}

status_t BDirectory::GetNextRef(entry_ref* ref)
{
	BEntry entry;
	const status_t s = GetNextEntry(&entry);
	return s == B_OK ? entry.GetRef(ref) : s;
}

status_t BDirectory::Rewind()
{
	fData->dir_cookie = 0;
	fData->dir_end = false;
	fData->piece_at = fData->piece_size = 0;
	return InitCheck();
}

// With a second fid, so that who goes through the directory is not sent back to its start.
int32 BDirectory::CountEntries()
{
	BDirectory other(*this);
	char name[B_FILE_NAME_LENGTH];
	int32 count = 0;
	if (other.InitCheck() != B_OK) {
		return other.InitCheck();
	}
	for (;;) {
		const status_t s = other.next_name(name, nullptr);
		if (s != B_OK) {
			return s == B_ENTRY_NOT_FOUND ? count : s;
		}
		count += dots(name) ? 0 : 1;
	}
}

status_t BDirectory::CreateDirectory(const char* path, BDirectory* dir)
{
	if (InitCheck() != B_OK || path == nullptr) {
		return InitCheck() != B_OK ? InitCheck() : B_BAD_VALUE;
	}
	Fid made;
	const status_t s =
	    open({fData->volume, fData->fid}, path,
		     KAOS_FS_WALK_CREATE | KAOS_FS_WALK_EXCL | KAOS_FS_WALK_MAKE_DIR, kAll, made);
	if (s != B_OK || dir == nullptr) {
		close(made);
		return s;
	}
	return dir->set_to(made.volume, made.number, B_OK);
}

status_t BDirectory::CreateFile(const char* path, BFile* file, bool fail_if_exists)
{
	if (InitCheck() != B_OK || path == nullptr) {
		return InitCheck() != B_OK ? InitCheck() : B_BAD_VALUE;
	}
	BFile local;
	BFile* const to = file != nullptr ? file : &local;
	return to->SetTo(this, path,
	                 uint32{B_READ_WRITE} | B_CREATE_FILE |
	                     (fail_if_exists ? uint32{B_FAIL_IF_EXISTS} : 0));
}

status_t BDirectory::CreateSymLink(const char* path, const char* link_to_path, BSymLink* link)
{
	if (InitCheck() != B_OK || path == nullptr || link_to_path == nullptr) {
		return InitCheck() != B_OK ? InitCheck() : B_BAD_VALUE;
	}
	BEntry entry;
	if (const status_t s = entry.SetTo(this, path); s != B_OK) {
		return s;
	}
	const status_t s = session(entry.fData->volume)
	                       ->symlink(me(), entry.fData->dir, entry.fData->name, link_to_path);
	return s == B_OK && link != nullptr ? link->SetTo(&entry) : s;
}

status_t create_directory(const char* path, mode_t)
{
	WholePath text;
	if (const status_t s = from_here(path, text); s != B_OK) {
		return s;
	}
	if (std::strlen(path) >= B_PATH_NAME_LENGTH) {
		return B_BAD_VALUE;
	}
	char part[B_PATH_NAME_LENGTH];
	for (size_t at = 1;; at++) {
		if (path[at] != '/' && path[at] != 0) {
			continue;
		}
		if (path[at - 1] != '/') { // not a doubled slash, and not the one at the end
			std::memcpy(part, path, at);
			part[at] = 0;
			Fid made;
			status_t s = open({}, part, KAOS_FS_WALK_CREATE | KAOS_FS_WALK_MAKE_DIR, kAll, made);
			if (s == B_FILE_EXISTS) { // which is well, if it is a directory
				s = open({}, part, KAOS_FS_WALK_DIRECTORY, 0, made);
			}
			close(made);
			if (s != B_OK) {
				return s;
			}
		}
		if (path[at] == 0) {
			return B_OK;
		}
	}
}
