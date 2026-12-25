// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BFile: a fid and a place in the file, which is this side's alone (HLD-06 §5.2).
#include "../app/message/caps.hpp"
#include "private/storage.hpp"

#include <Directory.h>
#include <Entry.h>
#include <File.h>
#include <cstdio>

using namespace BPrivate::Storage;

BFile::BFile() = default;
BFile::BFile(const entry_ref* ref, uint32 open_mode)
{
	(void)SetTo(ref, open_mode);
}
BFile::BFile(const BEntry* entry, uint32 open_mode)
{
	(void)SetTo(entry, open_mode);
}
BFile::BFile(const char* path, uint32 open_mode)
{
	(void)SetTo(path, open_mode);
}
BFile::BFile(const BDirectory* dir, const char* path, uint32 open_mode)
{
	(void)SetTo(dir, path, open_mode);
}
// A new fid of the same file, with the same place in it.
BFile::BFile(const BFile& file)
    : BNode(file), BPositionIO() // NOLINT(bugprone-copy-constructor-init): no state
{
	fData->open_mode = file.fData->open_mode;
	fData->position = file.fData->position;
}
BFile::~BFile() = default;

BFile& BFile::operator=(const BFile& file)
{
	if (this != &file) {
		fData->open_mode = file.fData->open_mode;
		BNode::operator=(file);
		fData->position = file.fData->position;
	}
	return *this;
}

uint32 BFile::rights_wanted() const
{
#if defined(KAOS_STORAGE_FLAW_ALL_RIGHTS)
	return kAll; // the control: B_READ_ONLY takes nothing away
#endif
	const uint32 how = fData->open_mode & 3;
	constexpr uint32 kChanges =
	    KAOS_FS_WRITE | KAOS_FS_WRITE_ATTR | KAOS_FS_CREATE | KAOS_FS_DELETE | KAOS_FS_RENAME;
	return how == B_READ_ONLY    ? kAll & ~kChanges
	       : how == B_WRITE_ONLY ? kAll & ~uint32{KAOS_FS_READ}
	                             : kAll;
}

status_t BFile::opened()
{
	fData->position = 0;
	// A directory is no file to write to.
	return (fData->mode & KAOS_MODE_TYPE) == KAOS_MODE_DIR && (fData->open_mode & 3) != B_READ_ONLY
	           ? B_IS_A_DIRECTORY
			   : B_OK;
}

status_t BFile::open_from(uint32 volume, uint32 from, const char* path, uint32 open_mode)
{
	fData->open_mode = open_mode;
	const uint32 flags = ((open_mode & B_CREATE_FILE) != 0 ? KAOS_FS_WALK_CREATE : 0) |
	                     ((open_mode & B_FAIL_IF_EXISTS) != 0 ? KAOS_FS_WALK_EXCL : 0) |
	                     ((open_mode & B_ERASE_FILE) != 0 ? KAOS_FS_WALK_TRUNCATE : 0);
	Fid fid;
	const status_t s = open({volume, from}, path, flags, BFile::rights_wanted(), fid);
	const status_t set = set_to(fid.volume, fid.number, s);
	if (set == B_OK && (open_mode & B_OPEN_AT_END) != 0) {
		(void)BFile::Seek(0, SEEK_END);
	}
	return set;
}

status_t BFile::SetTo(const char* path, uint32 open_mode)
{
	WholePath text;
	if (const status_t s = from_here(path, text); s != B_OK) {
		return set_to(0, 0, s);
	}
	return open_from(0, 0, path, open_mode);
}

status_t BFile::SetTo(const BDirectory* dir, const char* path, uint32 open_mode)
{
	if (dir == nullptr || dir->InitCheck() != B_OK || path == nullptr) {
		return set_to(0, 0, B_BAD_VALUE);
	}
	return open_from(dir->fData->volume, dir->fData->fid, path, open_mode);
}

status_t BFile::SetTo(const BEntry* entry, uint32 open_mode)
{
	if (entry == nullptr || entry->InitCheck() != B_OK) {
		return set_to(0, 0, entry == nullptr ? B_BAD_VALUE : entry->InitCheck());
	}
	if (entry->fData->cap == nullptr) {
		return open_from(entry->fData->volume, entry->fData->dir, entry->fData->name, open_mode);
	}
	// By what the ref carries: it opens the name, and makes the file if it may.
	fData->open_mode = open_mode;
	Fid fid;
	const status_t s = redeem(entry->fData->cap->handle(), entry->fData->volume,
	                          (open_mode & B_CREATE_FILE) != 0, fid, nullptr);
	status_t set = set_to(fid.volume, fid.number, s);
	if (set == B_OK && (open_mode & B_ERASE_FILE) != 0) {
		set = BFile::SetSize(0);
	}
	if (set == B_OK && (open_mode & B_OPEN_AT_END) != 0) {
		(void)BFile::Seek(0, SEEK_END);
	}
	return set;
}

status_t BFile::SetTo(const entry_ref* ref, uint32 open_mode)
{
	const BEntry entry(ref);
	return SetTo(&entry, open_mode);
}

bool BFile::IsReadable() const
{
	kaos_node_info info{};
	return InitCheck() == B_OK && stat({fData->volume, fData->fid}, info) == B_OK &&
	       (info.rights & KAOS_FS_READ) != 0;
}
bool BFile::IsWritable() const
{
	kaos_node_info info{};
	return InitCheck() == B_OK && stat({fData->volume, fData->fid}, info) == B_OK &&
	       (info.rights & KAOS_FS_WRITE) != 0;
}

ssize_t BFile::ReadAt(off_t position, void* buffer, size_t size)
{
	if (InitCheck() != B_OK || position < 0 || (buffer == nullptr && size != 0)) {
		return InitCheck() != B_OK ? InitCheck() : B_BAD_VALUE;
	}
	size_t total = 0;
	while (total < size) {
		size_t done = 0;
		const status_t s =
		    session(fData->volume)
		        ->read(me(), fData->fid, uint64(position) + total,
				       {static_cast<std::byte*>(buffer) + total, size - total}, done);
		if (s != B_OK) {
			return total != 0 ? ssize_t(total) : s;
		}
		if (done == 0) {
			break; // the file's end
		}
		total += done;
	}
	return ssize_t(total);
}

ssize_t BFile::WriteAt(off_t position, const void* buffer, size_t size)
{
	if (InitCheck() != B_OK || position < 0 || (buffer == nullptr && size != 0)) {
		return InitCheck() != B_OK ? InitCheck() : B_BAD_VALUE;
	}
	size_t total = 0;
	while (total < size) {
		size_t done = 0;
		const status_t s =
		    session(fData->volume)
		        ->write(me(), fData->fid, uint64(position) + total,
				        {static_cast<const std::byte*>(buffer) + total, size - total}, done);
		if (s != B_OK || done == 0) {
			return total != 0 ? ssize_t(total) : s != B_OK ? s : B_IO_ERROR;
		}
		total += done;
	}
	return ssize_t(total);
}

ssize_t BFile::Read(void* buffer, size_t size)
{
	const ssize_t n = ReadAt(fData->position, buffer, size);
	fData->position += n > 0 ? n : 0;
	return n;
}

ssize_t BFile::Write(const void* buffer, size_t size)
{
	const ssize_t n = WriteAt(fData->position, buffer, size);
	fData->position += n > 0 ? n : 0;
	return n;
}

off_t BFile::Seek(off_t position, uint32 seek_mode)
{
	off_t base = 0;
	if (InitCheck() != B_OK) {
		return InitCheck();
	}
	if (seek_mode == SEEK_CUR) {
		base = fData->position;
	} else if (seek_mode == SEEK_END) {
		if (const status_t s = BFile::GetSize(&base); s != B_OK) {
			return s;
		}
	} else if (seek_mode != SEEK_SET) {
		return B_BAD_VALUE;
	}
	if (position < -base) {
		return B_BAD_VALUE;
	}
	return fData->position = base + position;
}

off_t BFile::Position() const
{
	return InitCheck() != B_OK ? off_t(InitCheck()) : fData->position;
}

status_t BFile::SetSize(off_t size)
{
	if (InitCheck() != B_OK || size < 0) {
		return InitCheck() != B_OK ? InitCheck() : B_BAD_VALUE;
	}
	kaos_node_info with{};
	with.size = uint64(size);
	return session(fData->volume)->set_stat(me(), fData->fid, KAOS_FS_SET_SIZE, with);
}

status_t BFile::GetSize(off_t* size) const
{
	return BStatable::GetSize(size);
}
