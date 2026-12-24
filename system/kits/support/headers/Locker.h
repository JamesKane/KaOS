/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * BLocker (LLD-04.4 §4.2): a lock that its owner may take again. One atomic instruction each while
 * nobody waits. It is not fair: the first to come takes it.
 */
#ifndef _LOCKER_H
#define _LOCKER_H

#include <OS.h>

class B_PUBLIC B_ABI_PLAIN BLocker
{
  public:
	constexpr BLocker() = default;
	explicit BLocker(const char* name);
	/* There is one kind of lock, so the second argument changes nothing. */
	BLocker(const char* name, bool benaphore_style);
	explicit BLocker(bool benaphore_style);
	/* Threads that wait wake up, and their Lock() answers false. */
	virtual ~BLocker();
	BLocker(const BLocker&) = delete;
	BLocker& operator=(const BLocker&) = delete;

	bool Lock();
	status_t LockWithTimeout(bigtime_t timeout);
	/* Any thread may do it, as in BeOS. */
	void Unlock();

	thread_id LockingThread() const; /* 0: none */
	bool IsLocked() const;           /* by this thread */
	int32 CountLocks() const;        /* how often its owner has it */
	int32 CountLockRequests() const; /* the owner, and who waits */
	const char* Name() const { return fName; }

	/* For std::scoped_lock and its like. */
	void lock() { (void)Lock(); }
	bool try_lock() { return LockWithTimeout(0) == B_OK; }
	void unlock() { Unlock(); }

  private:
	benaphore fState = BENAPHORE_INITIALIZER;
	int32 fNesting = 0;
	int64 fOwner = 0; /* only the owner's own number is ever compared without the lock */
	int32 fRequests = 0;
	uint32 fGone = 0;
	char fName[B_OS_NAME_LENGTH] = {};
};

#endif /* _LOCKER_H */
