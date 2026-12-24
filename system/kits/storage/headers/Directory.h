/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
#ifndef _DIRECTORY_H
#define _DIRECTORY_H

#include <EntryList.h>
#include <Node.h>
#include <StorageDefs.h>

class BFile;
class BSymLink;

class B_PUBLIC BDirectory : public BNode, public BEntryList
{
  public:
	BDirectory();
	explicit BDirectory(const entry_ref* ref);
	explicit BDirectory(const node_ref* ref);
	explicit BDirectory(const BEntry* entry);
	explicit BDirectory(const char* path);
	BDirectory(const BDirectory* dir, const char* path);
	BDirectory(const BDirectory& dir);
	~BDirectory() override;

	/* The entry of the directory itself: where it is in its parent. */
	status_t GetEntry(BEntry* entry) const;
	bool IsRootDirectory() const;

	status_t FindEntry(const char* path, BEntry* entry, bool traverse = false) const;
	bool Contains(const char* path, int32 node_flags = B_ANY_NODE) const;
	bool Contains(const BEntry* entry, int32 node_flags = B_ANY_NODE) const;

	status_t GetNextEntry(BEntry* entry, bool traverse = false) override;
	status_t GetNextRef(entry_ref* ref) override;
	status_t Rewind() override;
	int32 CountEntries() override;

	status_t CreateDirectory(const char* path, BDirectory* dir);
	status_t CreateFile(const char* path, BFile* file, bool fail_if_exists = false);
	status_t CreateSymLink(const char* path, const char* link_to_path, BSymLink* link);

	BDirectory& operator=(const BDirectory& dir);

  private:
	friend class BEntry;
	friend class BFile;
	friend class BNode;

	status_t opened() override;
	uint32 rights_wanted() const override;
	uint32 walk_flags() const override;
	status_t next_name(char* name, uint64* node);
};

/* All of a path's directories are made, each if it is not there. */
B_PUBLIC status_t create_directory(const char* path, mode_t mode);

#endif /* _DIRECTORY_H */
