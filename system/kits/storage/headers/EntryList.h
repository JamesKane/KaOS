/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
#ifndef _ENTRY_LIST_H
#define _ENTRY_LIST_H

#include <SupportDefs.h>

class BEntry;
struct entry_ref;

/* What can be gone through entry by entry: a directory, a query. */
class B_PUBLIC BEntryList
{
  public:
	BEntryList();
	virtual ~BEntryList();
	BEntryList(const BEntryList&) = delete;
	BEntryList& operator=(const BEntryList&) = delete;

	/* B_ENTRY_NOT_FOUND at the end. */
	virtual status_t GetNextEntry(BEntry* entry, bool traverse = false) = 0;
	virtual status_t GetNextRef(entry_ref* ref) = 0;
	virtual status_t Rewind() = 0;
	virtual int32 CountEntries() = 0;

  private:
};

#endif /* _ENTRY_LIST_H */
