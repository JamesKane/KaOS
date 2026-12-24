/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
#ifndef _VOLUME_H
#define _VOLUME_H

#include <StorageDefs.h>

class BDirectory;

/* A volume that this team's namespace reaches. */
class B_PUBLIC BVolume
{
  public:
	BVolume();
	explicit BVolume(dev_t device);
	BVolume(const BVolume& volume);
	~BVolume(); // NOLINT(performance-trivially-destructible): out of line, LLD-11.1 §4.2

	status_t InitCheck() const;
	status_t SetTo(dev_t device);
	void Unset();

	dev_t Device() const;
	/* The volume's root as this team sees it: the first of its mounts. */
	status_t GetRootDirectory(BDirectory* directory) const;

	off_t Capacity() const;
	off_t FreeBytes() const;
	off_t BlockSize() const;
	status_t GetName(char* name) const; /* B_FILE_NAME_LENGTH bytes */

	bool IsReadOnly() const;
	bool IsPersistent() const;
	bool KnowsAttr() const;
	bool KnowsMime() const;
	bool KnowsQuery() const;

	bool operator==(const BVolume& volume) const;
	bool operator!=(const BVolume& volume) const;
	BVolume& operator=(const BVolume& volume);

  private:
	int32 fDevice; /* or, below 0, the status that it has instead */
};

#endif /* _VOLUME_H */
