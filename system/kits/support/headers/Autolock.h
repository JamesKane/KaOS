/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * Locks a BLocker or a BLooper as long as it lives.
 */
#ifndef _AUTOLOCK_H
#define _AUTOLOCK_H

#include <Locker.h>

class B_ABI_PLAIN BAutolock
{
  public:
	explicit BAutolock(BLocker* locker) : fLocker(locker), fLocked(locker->Lock()) {}
	explicit BAutolock(BLocker& locker) : BAutolock(&locker) {}
	~BAutolock() { Unlock(); }
	BAutolock(const BAutolock&) = delete;
	BAutolock& operator=(const BAutolock&) = delete;

	bool IsLocked() const { return fLocked; }
	bool Lock()
	{
		fLocked = fLocked || fLocker->Lock();
		return fLocked;
	}
	void Unlock()
	{
		if (fLocked) {
			fLocked = false;
			fLocker->Unlock();
		}
	}

  private:
	BLocker* fLocker;
	bool fLocked;
};

#endif /* _AUTOLOCK_H */
