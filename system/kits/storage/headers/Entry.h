/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * entry_ref: a name in a directory. BEntry: such a name, with the directory open.
 */
#ifndef _ENTRY_H
#define _ENTRY_H

#include <Statable.h>

namespace BPrivate {
class Cap;
}
class BDirectory;
class BPath;
namespace BPrivate {
struct EntryData;
}

struct B_PUBLIC B_ABI_PLAIN entry_ref {
	constexpr entry_ref() = default;
	entry_ref(dev_t device, ino_t directory, const char* name);
	entry_ref(const entry_ref& other);
	entry_ref(entry_ref&& other) noexcept;
	~entry_ref();
	entry_ref& operator=(const entry_ref& other);
	entry_ref& operator=(entry_ref&& other) noexcept;

	status_t set_name(const char* to);
	bool operator==(const entry_ref& other) const; /* the numbers and the name */

	dev_t device = -1;
	ino_t directory = -1;
	char* name = nullptr;
	/* What opens it (LLD-06.2). Null: the numbers and the name grant nothing. */
	BPrivate::Cap* cap = nullptr;
};

class B_PUBLIC BEntry : public BStatable
{
  public:
	BEntry();
	BEntry(const BDirectory* dir, const char* path, bool traverse = false);
	explicit BEntry(const entry_ref* ref, bool traverse = false);
	explicit BEntry(const char* path, bool traverse = false);
	BEntry(const BEntry& entry);
	~BEntry() override;

	status_t InitCheck() const;
	bool Exists() const;
	status_t GetStat(struct stat* st) const override;

	/* A path names an entry whose directory is there; the entry itself need not be. */
	status_t SetTo(const BDirectory* dir, const char* path, bool traverse = false);
	status_t SetTo(const entry_ref* ref, bool traverse = false);
	status_t SetTo(const char* path, bool traverse = false);
	void Unset();

	/* With what opens the entry, and makes it if it is not there. */
	status_t GetRef(entry_ref* ref) const;
	/* B_NOT_ALLOWED for an entry from a ref: who was given a name was not told where it is. */
	status_t GetPath(BPath* path) const;
	status_t GetParent(BEntry* entry) const;
	status_t GetParent(BDirectory* dir) const;
	status_t GetName(char* buffer) const; /* B_FILE_NAME_LENGTH bytes */

	/* Within the directory, or to a path that is relative to it; not to another volume. */
	status_t Rename(const char* path, bool clobber = false);
	status_t MoveTo(BDirectory* dir, const char* path = nullptr, bool clobber = false);
	status_t Remove();

	bool operator==(const BEntry& item) const;
	bool operator!=(const BEntry& item) const;
	BEntry& operator=(const BEntry& item);

  private:
	friend class BDirectory;
	friend class BFile;
	friend class BNode;
	friend class BSymLink;

	status_t node_of(uint32* volume, uint32* fid, bool* close) const override;
	status_t set_to(uint32 volume, uint32 from, bool relative, const char* path, bool traverse);

	BPrivate::EntryData* fData;
};

/* The entry that a path names in this team's namespace. */
B_PUBLIC status_t get_ref_for_path(const char* path, entry_ref* ref);

#endif /* _ENTRY_H */
