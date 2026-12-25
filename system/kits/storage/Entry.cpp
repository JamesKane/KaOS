// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BEntry: a name, and a fid of its directory (HLD-06 §5.2). An entry from a ref has no directory:
// it has what opens the name, and no more (LLD-06.2 §4.6).
#include "../app/message/caps.hpp"
#include "private/storage.hpp"

#include <Directory.h>
#include <Entry.h>
#include <Path.h>
#include <cstdlib>
#include <cstring>

using namespace BPrivate::Storage;

namespace {

BPrivate::Cap* share(BPrivate::Cap* cap)
{
	return BPrivate::Ref<BPrivate::Cap>::share(cap).leave();
}

} // namespace

BEntry::BEntry() : fData(new BPrivate::EntryData)
{
}
BEntry::BEntry(const BDirectory* dir, const char* path, bool traverse) : BEntry()
{
	(void)SetTo(dir, path, traverse);
}
BEntry::BEntry(const entry_ref* ref, bool traverse) : BEntry()
{
	(void)SetTo(ref, traverse);
}
BEntry::BEntry(const char* path, bool traverse) : BEntry()
{
	(void)SetTo(path, traverse);
}
BEntry::BEntry(const BEntry& entry) : BStatable(entry), fData(new BPrivate::EntryData)
{
	*this = entry;
}
BEntry::~BEntry()
{
	Unset();
	delete fData;
}

status_t BEntry::InitCheck() const
{
	return fData->status;
}

void BEntry::Unset()
{
	if (fData->cap == nullptr && fData->volume != 0) {
		close({fData->volume, fData->dir});
	}
	if (fData->cap != nullptr) {
		fData->cap->let_go();
	}
	std::free(fData->name);
	fData->name = nullptr;
	fData->cap = nullptr;
	fData->volume = fData->dir = 0;
	fData->status = B_NO_INIT;
}

BEntry& BEntry::operator=(const BEntry& item)
{
	if (this == &item) {
		return *this;
	}
	Unset();
	if (item.fData->status != B_OK) {
		fData->status = item.fData->status;
		return *this;
	}
	fData->name = ::strdup(item.fData->name);
	if (fData->name == nullptr) {
		fData->status = B_NO_MEMORY;
		return *this;
	}
	if (item.fData->cap != nullptr) {
		fData->cap = share(item.fData->cap);
		fData->directory = item.fData->directory;
		fData->volume = item.fData->volume;
		fData->status = B_OK;
		return *this;
	}
	Fid dir;
	fData->status = dup({item.fData->volume, item.fData->dir}, dir);
	fData->volume = dir.volume;
	fData->dir = dir.number;
	if (fData->status != B_OK) {
		std::free(fData->name);
		fData->name = nullptr;
	}
	return *this;
}

// `from`: a directory, if `relative`; else the path is absolute or the working directory's.
status_t BEntry::set_to(uint32 volume, uint32 from, bool relative, const char* path, bool traverse)
{
	Unset();
	WholePath text;
	if (const status_t s = relative ? path != nullptr ? B_OK : B_BAD_VALUE : from_here(path, text);
	    s != B_OK) {
		return fData->status = s;
	}
	char directory[B_PATH_NAME_LENGTH], leaf[B_FILE_NAME_LENGTH];
	const bool root = std::strspn(path, "/") == std::strlen(path) && path[0] == '/';
	if (root) {
		std::strcpy(directory, "/"); // the root is in itself, as `.`
		std::strcpy(leaf, ".");
	} else if (!split(path, directory, leaf)) {
		return fData->status =
		           std::strlen(path) >= B_PATH_NAME_LENGTH ? B_NAME_TOO_LONG : B_BAD_VALUE;
	}
	const Fid start = relative && directory[0] != '/' ? Fid{volume, from} : Fid{};
	Fid dir;
	if (const status_t s = open(start, directory, KAOS_FS_WALK_DIRECTORY, kAll, dir); s != B_OK) {
		return fData->status = s;
	}
	if (traverse && !root) {
		// What the link means: its node is found, and the name that the node has.
		kaos_node_info info{};
		Fid node;
		if (open(dir, leaf, KAOS_FS_WALK_NO_FOLLOW, 0, node, &info) == B_OK) {
			close(node);
			if ((info.mode & KAOS_MODE_TYPE) == KAOS_MODE_LINK) {
				char whole[B_PATH_NAME_LENGTH];
				size_t size = 0;
				status_t s = open(dir, leaf, 0, KAOS_FS_READ, node);
				close(dir);
				if (s == B_OK) {
					s = names()->path_of(me(), node, whole, size);
					close(node);
				}
				return s == B_OK ? set_to(0, 0, false, whole, false) : fData->status = s;
			}
		}
	}
	fData->name = ::strdup(leaf);
	if (fData->name == nullptr) {
		close(dir);
		return fData->status = B_NO_MEMORY;
	}
	fData->volume = dir.volume;
	fData->dir = dir.number;
	return fData->status = B_OK;
}

status_t BEntry::SetTo(const char* path, bool traverse)
{
	return set_to(0, 0, false, path, traverse);
}

status_t BEntry::SetTo(const BDirectory* dir, const char* path, bool traverse)
{
	if (dir == nullptr || dir->InitCheck() != B_OK) {
		Unset();
		return fData->status = B_BAD_VALUE;
	}
	return set_to(dir->fData->volume, dir->fData->fid, true, path, traverse);
}

status_t BEntry::SetTo(const entry_ref* ref, bool)
{
	Unset();
	if (ref == nullptr || ref->name == nullptr) {
		return fData->status = B_BAD_VALUE;
	}
	if (ref->cap == nullptr) {
		return fData->status = B_NOT_ALLOWED; // numbers and a name grant nothing
	}
	fData->name = ::strdup(ref->name);
	if (fData->name == nullptr) {
		return fData->status = B_NO_MEMORY;
	}
	fData->cap = share(ref->cap);
	fData->directory = uint64(ref->directory);
	fData->volume = uint32(ref->device);
	return fData->status = B_OK;
}

status_t BEntry::node_of(uint32* volume, uint32* fid, bool* close_it) const
{
	if (fData->status != B_OK) {
		return fData->status;
	}
	Fid node;
	const status_t s =
	    fData->cap != nullptr
	        ? redeem(fData->cap->handle(), fData->volume, false, node, nullptr)
	        : open({fData->volume, fData->dir}, fData->name, KAOS_FS_WALK_NO_FOLLOW, kAll, node);
	*volume = node.volume;
	*fid = node.number;
	*close_it = true;
	return s;
}

bool BEntry::Exists() const
{
	uint32 volume = 0, fid = 0;
	bool close_it = false;
	if (node_of(&volume, &fid, &close_it) != B_OK) {
		return false;
	}
	close({volume, fid});
	return true;
}

status_t BEntry::GetStat(struct stat* st) const
{
	uint32 volume = 0, fid = 0;
	bool close_it = false;
	if (st == nullptr) {
		return B_BAD_VALUE;
	}
	if (const status_t s = node_of(&volume, &fid, &close_it); s != B_OK) {
		return s;
	}
	kaos_node_info info{};
	const status_t s = stat({volume, fid}, info);
	close({volume, fid});
	if (s == B_OK) {
		to_stat(info, *st);
	}
	return s;
}

status_t BEntry::GetRef(entry_ref* ref) const
{
	if (fData->status != B_OK || ref == nullptr) {
		return fData->status != B_OK ? fData->status : B_BAD_VALUE;
	}
	entry_ref made;
	made.device = dev_t(fData->volume);
	if (const status_t s = made.set_name(fData->name); s != B_OK) {
		return s;
	}
	if (fData->cap != nullptr) {
		made.directory = ino_t(fData->directory);
		made.cap = share(fData->cap);
	} else {
		kaos_node_info info{};
		if (const status_t s = stat({fData->volume, fData->dir}, info); s != B_OK) {
			return s;
		}
		made.directory = ino_t(info.ino);
		kaos_handle_t badge = 0;
		const uint32 rights = info.rights & (kRefRights | KAOS_FS_CREATE);
		if ((info.rights & KAOS_FS_EXPORT) != 0 &&
		    session(fData->volume)->export_entry(me(), fData->dir, fData->name, rights, badge) ==
		        B_OK) {
			made.cap = new (std::nothrow) BPrivate::SharedHandle(badge);
			if (made.cap == nullptr) {
				BPrivate::close_handle(badge);
				return B_NO_MEMORY;
			}
		}
	}
	*ref = std::move(made);
	return B_OK;
}

status_t BEntry::GetPath(BPath* path) const
{
	if (fData->status != B_OK || path == nullptr) {
		return fData->status != B_OK ? fData->status : B_BAD_VALUE;
	}
	char text[B_PATH_NAME_LENGTH];
	size_t size = 0;
	if (fData->cap != nullptr) {
		// What opens a name does not say where the name is (LLD-06.2 §4.6): who was given a
		// ref was not given its directory.
		return B_NOT_ALLOWED;
	}
	if (const status_t s = names()->path_of(me(), {fData->volume, fData->dir}, text, size);
	    s != B_OK) {
		return s;
	}
	return std::strcmp(fData->name, ".") == 0 ? path->SetTo(text) : path->SetTo(text, fData->name);
}

status_t BEntry::GetParent(BEntry* entry) const
{
	if (fData->status != B_OK || entry == nullptr || fData->cap != nullptr) {
		return fData->status != B_OK ? fData->status
		       : entry == nullptr    ? B_BAD_VALUE
		                             : B_NOT_ALLOWED;
	}
	char text[B_PATH_NAME_LENGTH];
	size_t size = 0;
	if (std::strcmp(fData->name, ".") == 0) {
		return B_ENTRY_NOT_FOUND; // the root has none
	}
	const status_t s = names()->path_of(me(), {fData->volume, fData->dir}, text, size);
	return s == B_OK ? entry->SetTo(text) : s;
}

status_t BEntry::GetParent(BDirectory* dir) const
{
	if (fData->status != B_OK || dir == nullptr || fData->cap != nullptr) {
		return fData->status != B_OK ? fData->status : dir == nullptr ? B_BAD_VALUE : B_NOT_ALLOWED;
	}
	if (std::strcmp(fData->name, ".") == 0) {
		return B_ENTRY_NOT_FOUND;
	}
	Fid mine;
	const status_t s = dup({fData->volume, fData->dir}, mine);
	return dir->set_to(mine.volume, mine.number, s);
}

status_t BEntry::GetName(char* buffer) const
{
	if (fData->status != B_OK || buffer == nullptr) {
		return fData->status != B_OK ? fData->status : B_BAD_VALUE;
	}
	const char* const name = std::strcmp(fData->name, ".") == 0 ? "/" : fData->name;
	std::memcpy(buffer, name,
	            std::strlen(name) + 1); // B_FILE_NAME_LENGTH bytes, as split() made sure
	return B_OK;
}

status_t BEntry::Rename(const char* path, bool clobber)
{
	if (fData->status != B_OK || fData->cap != nullptr) {
		return fData->status != B_OK ? fData->status : B_NOT_ALLOWED;
	}
	BDirectory here;
	if (const status_t s = GetParent(&here); s != B_OK) {
		return s;
	}
	return MoveTo(&here, path, clobber);
}

status_t BEntry::MoveTo(BDirectory* dir, const char* path, bool clobber)
{
	if (fData->status != B_OK || fData->cap != nullptr || dir == nullptr ||
	    dir->InitCheck() != B_OK) {
		return fData->status != B_OK   ? fData->status
		       : fData->cap != nullptr ? B_NOT_ALLOWED
		                               : B_BAD_VALUE;
	}
	BEntry target;
	if (const status_t s = target.SetTo(dir, path != nullptr ? path : fData->name); s != B_OK) {
		return s;
	}
	if (target.fData->volume != fData->volume) {
		return B_CROSS_DEVICE_LINK;
	}
	const status_t s = session(fData->volume)
	                       ->rename(me(), fData->dir, fData->name, target.fData->dir,
	                                target.fData->name, clobber ? 0 : KAOS_FS_RENAME_NO_REPLACE);
	if (s == B_OK) {
		*this = target;
	}
	return s;
}

status_t BEntry::Remove()
{
	if (fData->status != B_OK || fData->cap != nullptr) {
		return fData->status != B_OK ? fData->status : B_NOT_ALLOWED;
	}
	return session(fData->volume)->remove(me(), fData->dir, fData->name, 0, 0);
}

bool BEntry::operator==(const BEntry& item) const
{
	if (fData->status != B_OK || item.fData->status != B_OK) {
		return fData->status == B_NO_INIT && item.fData->status == B_NO_INIT;
	}
	entry_ref a, b;
	return GetRef(&a) == B_OK && item.GetRef(&b) == B_OK && a == b;
}
bool BEntry::operator!=(const BEntry& item) const
{
	return !(*this == item);
}

status_t get_ref_for_path(const char* path, entry_ref* ref)
{
	const BEntry entry(path);
	return entry.InitCheck() != B_OK ? entry.InitCheck() : entry.GetRef(ref);
}
