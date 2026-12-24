// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BPath: text. It names something in this team's namespace, and grants nothing.
#include "private/storage.hpp"

#include <Directory.h>
#include <Entry.h>
#include <Path.h>
#include <cstdlib>
#include <cstring>

using namespace BPrivate::Storage;

namespace {

// `.`, `..` and doubled slashes taken out of an absolute path, in place. `..` at the root stays
// at the root.
void tidy(char* path)
{
	size_t out = 1;
	for (size_t at = 1; path[at] != 0;) {
		size_t end = at;
		while (path[end] != 0 && path[end] != '/') {
			end++;
		}
		const size_t n = end - at;
		if (n == 2 && path[at] == '.' && path[at + 1] == '.') {
			while (out > 1 && path[out - 1] != '/') {
				out--;
			}
			out = out > 1 ? out - 1 : 1; // the slash before it too
		} else if (n != 0 && !(n == 1 && path[at] == '.')) {
			if (out > 1) {
				path[out++] = '/';
			}
			std::memmove(path + out, path + at, n);
			out += n;
		}
		at = path[end] == 0 ? end : end + 1;
	}
	path[out] = 0;
}

} // namespace

BPath::BPath() : fData(new BPrivate::PathData)
{
}
BPath::BPath(const BPath& path) : fData(new BPrivate::PathData)
{
	*this = path;
}
BPath::BPath(const entry_ref* ref) : fData(new BPrivate::PathData)
{
	(void)SetTo(ref);
}
BPath::BPath(const BEntry* entry) : fData(new BPrivate::PathData)
{
	(void)SetTo(entry);
}
BPath::BPath(const char* dir, const char* leaf, bool normalize) : fData(new BPrivate::PathData)
{
	(void)SetTo(dir, leaf, normalize);
}
BPath::BPath(const BDirectory* dir, const char* leaf, bool normalize)
    : fData(new BPrivate::PathData)
{
	(void)SetTo(dir, leaf, normalize);
}
BPath::~BPath()
{
	std::free(fData->name);
	delete fData;
}

status_t BPath::InitCheck() const
{
	return fData->status;
}

void BPath::Unset()
{
	std::free(fData->name);
	fData->name = nullptr;
	fData->status = B_NO_INIT;
}

status_t BPath::SetTo(const char* path, const char* leaf, bool normalize)
{
	// `path` may be this one's own text.
	char* text = nullptr;
	status_t s = B_OK;
	const size_t a = path != nullptr ? std::strlen(path) : 0,
	             b = leaf != nullptr ? std::strlen(leaf) : 0;
	if (path == nullptr || path[0] != '/' || (leaf != nullptr && leaf[0] == '/')) {
		s = B_BAD_VALUE; // a relative path would need a working directory, which the kit has none
		                 // of
	} else if (a + b + 2 > B_PATH_NAME_LENGTH) {
		s = B_NAME_TOO_LONG;
	} else {
		text = static_cast<char*>(std::malloc(a + b + 2));
		s = text == nullptr ? B_NO_MEMORY : B_OK;
	}
	if (s == B_OK) {
		std::memcpy(text, path, a);
		text[a] = '/';
		std::memcpy(text + a + 1, leaf != nullptr ? leaf : "", b);
		text[a + 1 + b] = 0;
		tidy(text);
		if (normalize) {
			// What it names must be there, but for its last part.
			BEntry entry(text);
			s = entry.InitCheck();
		}
	}
	Unset();
	if (s != B_OK) {
		std::free(text);
	} else {
		fData->name = text;
	}
	return fData->status = s;
}

status_t BPath::SetTo(const BEntry* entry)
{
	Unset();
	return fData->status = entry != nullptr ? entry->GetPath(this) : B_BAD_VALUE;
}

status_t BPath::SetTo(const entry_ref* ref)
{
	const BEntry entry(ref);
	return SetTo(&entry);
}

status_t BPath::SetTo(const BDirectory* dir, const char* leaf, bool normalize)
{
	BEntry entry;
	BPath of;
	const status_t s = dir != nullptr ? dir->GetEntry(&entry) : B_BAD_VALUE;
	if (s != B_OK || entry.GetPath(&of) != B_OK) {
		Unset();
		return fData->status = s != B_OK ? s : B_ENTRY_NOT_FOUND;
	}
	return SetTo(of.Path(), leaf, normalize);
}

status_t BPath::Append(const char* path, bool normalize)
{
	return fData->status != B_OK ? fData->status : SetTo(fData->name, path, normalize);
}

const char* BPath::Path() const
{
	return fData->name;
}

const char* BPath::Leaf() const
{
	if (fData->name == nullptr) {
		return nullptr;
	}
	const char* const slash = std::strrchr(fData->name, '/');
	return slash[1] == 0 ? slash : slash + 1; // the root's leaf is `/`
}

status_t BPath::GetParent(BPath* path) const
{
	if (fData->status != B_OK || path == nullptr) {
		return fData->status != B_OK ? fData->status : B_BAD_VALUE;
	}
	if (fData->name[1] == 0) {
		return B_ENTRY_NOT_FOUND; // the root has none
	}
	return path->SetTo(fData->name, "..");
}

bool BPath::IsAbsolute() const
{
	return fData->name != nullptr && fData->name[0] == '/';
}

bool BPath::operator==(const BPath& item) const
{
	return *this == item.Path();
}
bool BPath::operator==(const char* path) const
{
	return fData->name == nullptr || path == nullptr ? fData->name == path
	                                                 : std::strcmp(fData->name, path) == 0;
}
bool BPath::operator!=(const BPath& item) const
{
	return !(*this == item);
}
bool BPath::operator!=(const char* path) const
{
	return !(*this == path);
}
BPath& BPath::operator=(const BPath& item)
{
	if (this != &item) {
		*this = item.Path();
		fData->status = item.fData->status != B_OK ? item.fData->status : fData->status;
	}
	return *this;
}
BPath& BPath::operator=(const char* path)
{
	if (path == nullptr) {
		Unset();
	} else {
		(void)SetTo(path);
	}
	return *this;
}
