// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "private/storage.hpp"

#include <Directory.h>
#include <Entry.h>
#include <SymLink.h>

using namespace BPrivate::Storage;

BSymLink::BSymLink() = default;
BSymLink::BSymLink(const entry_ref* ref)
{
	(void)SetTo(ref);
}
BSymLink::BSymLink(const BEntry* entry)
{
	(void)SetTo(entry);
}
BSymLink::BSymLink(const char* path)
{
	(void)SetTo(path);
}
BSymLink::BSymLink(const BDirectory* dir, const char* path)
{
	(void)SetTo(dir, path);
}
BSymLink::BSymLink(const BSymLink& link) : BNode(link)
{
}
BSymLink::~BSymLink() = default;

BSymLink& BSymLink::operator=(const BSymLink& link)
{
	if (this != &link) {
		BNode::operator=(link);
	}
	return *this;
}

// The link itself, not what it means. As in BeOS a BSymLink may be set to what is no link:
// then ReadLink() says so.
uint32 BSymLink::walk_flags() const
{
	return KAOS_FS_WALK_NO_FOLLOW;
}
status_t BSymLink::opened()
{
	return B_OK;
}

ssize_t BSymLink::ReadLink(char* buffer, size_t size)
{
	if (InitCheck() != B_OK || buffer == nullptr) {
		return InitCheck() != B_OK ? InitCheck() : B_BAD_VALUE;
	}
	if ((fData->mode & KAOS_MODE_TYPE) != KAOS_MODE_LINK) {
		return B_BAD_VALUE;
	}
	char text[B_PATH_NAME_LENGTH];
	size_t length = 0;
	if (const status_t s = session(fData->volume)->read_link(me(), fData->fid, text, length);
	    s != B_OK) {
		return s;
	}
	const size_t n = length < size ? length : size;
	__builtin_memcpy(buffer, text, n);
	if (n < size) {
		buffer[n] = 0;
	}
	return ssize_t(length);
}

bool BSymLink::IsAbsolute()
{
	char first[2] = {};
	return ReadLink(first, 1) > 0 && first[0] == '/';
}
