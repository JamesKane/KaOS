// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BNode: a fid, and the attribute calls on it (HLD-06 §5.2).
#include "../app/message/caps.hpp"
#include "private/storage.hpp"

#include <Directory.h>
#include <Entry.h>
#include <Node.h>
#include <String.h>
#include <TypeConstants.h>
#include <cstdlib>
#include <cstring>

using namespace BPrivate::Storage;

BNode::BNode() : fData(new BPrivate::NodeData)
{
}
BNode::BNode(const entry_ref* ref) : BNode()
{
	(void)SetTo(ref);
}
BNode::BNode(const BEntry* entry) : BNode()
{
	(void)SetTo(entry);
}
BNode::BNode(const char* path) : BNode()
{
	(void)SetTo(path);
}
BNode::BNode(const BDirectory* dir, const char* path) : BNode()
{
	(void)SetTo(dir, path);
}
BNode::BNode(const node_ref* ref) : BNode()
{
	(void)SetTo(ref);
}
BNode::BNode(const BNode& node) : BStatable(node), fData(new BPrivate::NodeData)
{
	*this = node;
}
BNode::~BNode()
{
	Unset();
	delete fData;
}
status_t BNode::opened()
{
	return B_OK;
}
uint32 BNode::rights_wanted() const
{
	return kAll;
}
// A BNode of a link's name is the link, as in BeOS; a directory or a file is what the link means.
uint32 BNode::walk_flags() const
{
	return KAOS_FS_WALK_NO_FOLLOW;
}

status_t BNode::InitCheck() const
{
	return fData->status;
}

void BNode::Unset()
{
	if (fData->status == B_OK) {
		close({fData->volume, fData->fid});
	}
	std::free(fData->piece);
	const uint32 open_mode = fData->open_mode; // a file's, which it set before it opens
	*fData = {};
	fData->open_mode = open_mode;
}

// The fid is this one's from here on, if `status` is B_OK and the subclass takes its kind.
status_t BNode::set_to(uint32 volume, uint32 fid, status_t status)
{
	Unset();
	if (status == B_OK) {
		kaos_node_info info{};
		status = stat({volume, fid}, info);
		fData->volume = volume;
		fData->fid = fid;
		fData->mode = info.mode;
		fData->status = B_OK;
		if (status == B_OK) {
			// The subclass's, when its SetTo() comes here; in BNode's own constructor BNode's,
			// which is the right one there.
			status = opened(); // NOLINT(clang-analyzer-optin.cplusplus.VirtualCall)
		}
		if (status != B_OK) {
			Unset();
		}
	}
	fData->status = status;
	return status;
}

status_t BNode::SetTo(const char* path)
{
	Fid fid;
	// A relative path would need a working directory, which this kit has none of.
	const status_t s = path != nullptr && path[0] == '/'
	                       ? open({}, path, walk_flags(), rights_wanted(), fid)
	                       : B_BAD_VALUE;
	return set_to(fid.volume, fid.number, s);
}

status_t BNode::SetTo(const BDirectory* dir, const char* path)
{
	if (dir == nullptr || dir->InitCheck() != B_OK || path == nullptr) {
		return set_to(0, 0, B_BAD_VALUE);
	}
	Fid fid;
	const status_t s =
	    open({dir->fData->volume, dir->fData->fid}, path, walk_flags(), rights_wanted(), fid);
	return set_to(fid.volume, fid.number, s);
}

status_t BNode::SetTo(const BEntry* entry)
{
	if (entry == nullptr || entry->InitCheck() != B_OK) {
		return set_to(0, 0, entry == nullptr ? B_BAD_VALUE : entry->InitCheck());
	}
	Fid fid;
	// A ref's entry has what opens the name, and no directory to walk from.
	const status_t s =
	    entry->fData->cap != nullptr
	        ? redeem(entry->fData->cap->handle(), entry->fData->volume, false, fid, nullptr)
	        : open({entry->fData->volume, entry->fData->dir}, entry->fData->name, walk_flags(),
	               rights_wanted(), fid);
	return set_to(fid.volume, fid.number, s);
}

status_t BNode::SetTo(const entry_ref* ref)
{
	const BEntry entry(ref);
	return SetTo(&entry);
}

status_t BNode::SetTo(const node_ref* ref)
{
	if (ref == nullptr || ref->cap == nullptr) {
		return set_to(0, 0, ref == nullptr ? B_BAD_VALUE : B_NOT_ALLOWED); // numbers grant nothing
	}
	Fid fid;
	const status_t s = redeem(ref->cap->handle(), uint32(ref->device), false, fid, nullptr);
	return set_to(fid.volume, fid.number, s);
}

BNode& BNode::operator=(const BNode& node)
{
	if (this != &node) {
		Fid fid;
		const status_t s = node.fData->status == B_OK
		                       ? dup({node.fData->volume, node.fData->fid}, fid)
		                       : node.fData->status;
		(void)set_to(fid.volume, fid.number, s);
	}
	return *this;
}

bool BNode::operator==(const BNode& node) const
{
	kaos_node_info a{}, b{};
	if (fData->status != B_OK || node.fData->status != B_OK) {
		return fData->status == B_NO_INIT && node.fData->status == B_NO_INIT;
	}
	return stat({fData->volume, fData->fid}, a) == B_OK &&
	       stat({node.fData->volume, node.fData->fid}, b) == B_OK && a.volume == b.volume &&
	       a.ino == b.ino;
}
bool BNode::operator!=(const BNode& node) const
{
	return !(*this == node);
}

status_t BNode::node_of(uint32* volume, uint32* fid, bool* close_it) const
{
	*volume = fData->volume;
	*fid = fData->fid;
	*close_it = false;
	return fData->status;
}

status_t BNode::GetStat(struct stat* st) const
{
	kaos_node_info info{};
	if (fData->status != B_OK || st == nullptr) {
		return st == nullptr ? B_BAD_VALUE : fData->status;
	}
	const status_t s = stat({fData->volume, fData->fid}, info);
	if (s == B_OK) {
		to_stat(info, *st);
	}
	return s;
}

status_t BNode::Lock()
{
	return fData->status != B_OK
	           ? fData->status
			   : session(fData->volume)->lock(me(), fData->fid, KAOS_FS_LOCK_NODE, false);
}
status_t BNode::Unlock()
{
	return fData->status != B_OK
	           ? fData->status
			   : session(fData->volume)->lock(me(), fData->fid, KAOS_FS_LOCK_UNLOCK, false);
}
status_t BNode::Sync()
{
	return fData->status != B_OK ? fData->status
	                             : session(fData->volume)->sync(me(), fData->fid, false);
}

ssize_t BNode::WriteAttr(const char* name, type_code type, off_t offset, const void* buffer,
                         size_t length)
{
	if (fData->status != B_OK || name == nullptr || (buffer == nullptr && length != 0) ||
	    offset < 0) {
		return fData->status != B_OK ? fData->status : B_BAD_VALUE;
	}
	// As BeOS's file system did: what is written at 0 is the attribute from then on.
	const status_t s =
	    session(fData->volume)
	        ->attr_write(me(), fData->fid, name, type, uint64(offset),
			             {static_cast<const std::byte*>(buffer), length}, offset == 0);
	return s == B_OK ? ssize_t(length) : s;
}

ssize_t BNode::ReadAttr(const char* name, type_code, off_t offset, void* buffer,
                        size_t length) const
{
	if (fData->status != B_OK || name == nullptr || (buffer == nullptr && length != 0) ||
	    offset < 0) {
		return fData->status != B_OK ? fData->status : B_BAD_VALUE;
	}
	size_t total = 0;
	while (total < length) {
		size_t done = 0;
		uint32 type = 0;
		uint64 size = 0;
		const status_t s =
		    session(fData->volume)
		        ->attr_read(me(), fData->fid, name, uint64(offset) + total,
				            {static_cast<std::byte*>(buffer) + total, length - total}, done, type,
				            size);
		if (s != B_OK) {
			return s;
		}
		if (done == 0) {
			break;
		}
		total += done;
	}
	return ssize_t(total);
}

status_t BNode::RemoveAttr(const char* name)
{
	return fData->status != B_OK ? fData->status
	       : name == nullptr     ? B_BAD_VALUE
	                             : session(fData->volume)->attr_remove(me(), fData->fid, name);
}

status_t BNode::RenameAttr(const char* old_name, const char* new_name)
{
	if (fData->status != B_OK || old_name == nullptr || new_name == nullptr) {
		return fData->status != B_OK ? fData->status : B_BAD_VALUE;
	}
	return session(fData->volume)->attr_rename(me(), fData->fid, old_name, new_name);
}

status_t BNode::GetAttrInfo(const char* name, struct attr_info* info) const
{
	if (fData->status != B_OK || name == nullptr || info == nullptr) {
		return fData->status != B_OK ? fData->status : B_BAD_VALUE;
	}
	uint32 type = 0;
	uint64 size = 0;
	const status_t s = session(fData->volume)->attr_info(me(), fData->fid, name, type, size);
	if (s == B_OK) {
		info->type = type;
		info->size = off_t(size);
	}
	return s;
}

status_t BNode::GetNextAttrName(char* buffer)
{
	if (fData->status != B_OK || buffer == nullptr) {
		return fData->status != B_OK ? fData->status : B_BAD_VALUE;
	}
	if (fData->attr_end) {
		return B_ENTRY_NOT_FOUND;
	}
	uint64 next = 0, size = 0;
	uint32 type = 0;
	size_t name_size = 0;
	const status_t s = session(fData->volume)
	                       ->attr_list(me(), fData->fid, fData->attr_cookie, next,
	                                   {buffer, B_FILE_NAME_LENGTH - 1}, name_size, type, size);
	if (s != B_OK) {
		return s;
	}
	if (name_size == 0) {
		fData->attr_end = true;
		return B_ENTRY_NOT_FOUND;
	}
	buffer[name_size] = 0;
	fData->attr_cookie = next;
	fData->attr_end = next == 0;
	return B_OK;
}

status_t BNode::RewindAttrs()
{
	fData->attr_cookie = 0;
	fData->attr_end = false;
	return fData->status;
}

status_t BNode::WriteAttrString(const char* name, const BString* data)
{
	if (data == nullptr) {
		return B_BAD_VALUE;
	}
	// With its NUL, as BeOS's programs expect to find it.
	const ssize_t n = WriteAttr(name, B_STRING_TYPE, 0, data->String(), size_t(data->Length()) + 1);
	return n < 0 ? status_t(n) : B_OK;
}

status_t BNode::ReadAttrString(const char* name, BString* result) const
{
	attr_info info{};
	if (result == nullptr) {
		return B_BAD_VALUE;
	}
	if (const status_t s = GetAttrInfo(name, &info); s != B_OK) {
		return s;
	}
	char* const to = result->LockBuffer(int32(info.size) + 1);
	if (to == nullptr) {
		return B_NO_MEMORY;
	}
	const ssize_t n = ReadAttr(name, B_STRING_TYPE, 0, to, size_t(info.size));
	to[n > 0 ? n : 0] = 0;
	result->UnlockBuffer();
	return n < 0 ? status_t(n) : B_OK;
}
