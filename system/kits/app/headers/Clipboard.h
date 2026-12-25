/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * BClipboard (LLD-03.4 §4.8): a message that programs share by its name. "system" is everybody's to
 * write, and to read for the active program and those that the user lets; for the others it is
 * empty. One of another name belongs to the program that wrote it first.
 */
#ifndef _CLIPBOARD_H
#define _CLIPBOARD_H

#include <Messenger.h>

class BMessage;
namespace BPrivate {
struct ClipboardData;
}

enum { B_CLIPBOARD_CHANGED = 'CLCH' }; /* with "be:clipboard", its name */

class B_PUBLIC BClipboard
{
  public:
	explicit BClipboard(const char* name, bool transient = false);
	virtual ~BClipboard();
	BClipboard(const BClipboard&) = delete;
	BClipboard& operator=(const BClipboard&) = delete;

	const char* Name() const;
	uint32 LocalCount() const;  /* of changes, when Data() was fetched */
	uint32 SystemCount() const; /* now */
	status_t StartWatching(const BMessenger& target);
	status_t StopWatching(const BMessenger& target);

	/* Fetches what is there. The rest is for who has the lock. */
	bool Lock();
	void Unlock();
	bool IsLocked() const;
	status_t Clear();
	status_t Commit(bool fail_if_changed = false); /* B_NOT_ALLOWED: another program's */
	status_t Revert();
	BMessenger DataSource() const;
	BMessage* Data() const; /* the clipboard's; what one adds to it is seen after Commit() */

  private:
	BPrivate::ClipboardData* fData;
};

B_PUBLIC extern BClipboard* be_clipboard;

#endif /* _CLIPBOARD_H */
