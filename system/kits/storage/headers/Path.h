/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
#ifndef _PATH_H
#define _PATH_H

#include <StorageDefs.h>

class BDirectory;
class BEntry;
struct entry_ref;
namespace BPrivate {
struct PathData;
}

/* A path of this team's namespace as text. It holds no authority. */
class B_PUBLIC BPath
{
  public:
	BPath();
	BPath(const BPath& path);
	explicit BPath(const entry_ref* ref);
	explicit BPath(const BEntry* entry);
	BPath(const char* dir, const char* leaf = nullptr, bool normalize = false);
	BPath(const BDirectory* dir, const char* leaf = nullptr, bool normalize = false);
	~BPath();

	status_t InitCheck() const;

	status_t SetTo(const entry_ref* ref);
	status_t SetTo(const BEntry* entry);
	/* Absolute. `.`, `..` and doubled slashes are taken out; with `normalize` the path must
	 * also name what is there. */
	status_t SetTo(const char* path, const char* leaf = nullptr, bool normalize = false);
	status_t SetTo(const BDirectory* dir, const char* leaf = nullptr, bool normalize = false);
	void Unset();

	status_t Append(const char* path, bool normalize = false);

	const char* Path() const;
	const char* Leaf() const;
	status_t GetParent(BPath* path) const;
	bool IsAbsolute() const;

	bool operator==(const BPath& item) const;
	bool operator==(const char* path) const;
	bool operator!=(const BPath& item) const;
	bool operator!=(const char* path) const;
	BPath& operator=(const BPath& item);
	BPath& operator=(const char* path);

  private:
	BPrivate::PathData* fData;
};

#endif /* _PATH_H */
