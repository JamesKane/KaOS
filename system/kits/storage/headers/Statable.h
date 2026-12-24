/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
#ifndef _STATABLE_H
#define _STATABLE_H

#include <SupportDefs.h>
#include <sys/stat.h>

struct node_ref;
class BVolume;

/* What a node says of itself, for BEntry and BNode. */
class B_PUBLIC BStatable
{
  public:
	BStatable();
	virtual ~BStatable();
	BStatable(const BStatable&);
	BStatable& operator=(const BStatable&);

	virtual status_t GetStat(struct stat* st) const = 0;

	bool IsFile() const;
	bool IsDirectory() const;
	bool IsSymLink() const;

	/* With what opens the node: who has the ref may open it (LLD-06.2 §4.6). */
	status_t GetNodeRef(node_ref* ref) const;

	status_t GetOwner(uid_t* owner) const;
	status_t SetOwner(uid_t owner);
	status_t GetGroup(gid_t* group) const;
	status_t SetGroup(gid_t group);
	status_t GetPermissions(mode_t* permissions) const;
	status_t SetPermissions(mode_t permissions);
	status_t GetSize(off_t* size) const;
	status_t GetModificationTime(time_t* mtime) const;
	status_t SetModificationTime(time_t mtime);
	status_t GetCreationTime(time_t* ctime) const;
	status_t SetCreationTime(time_t ctime);
	status_t GetAccessTime(time_t* atime) const;
	status_t SetAccessTime(time_t atime);
	status_t GetVolume(BVolume* volume) const;

  private:
	friend class BEntry;
	friend class BNode;

	/* The node itself, opened for this call: the kit's own. */
	virtual status_t node_of(uint32* volume, uint32* fid, bool* close) const = 0;
};

#endif /* _STATABLE_H */
