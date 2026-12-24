// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BLocker (LLD-04.4 §4.2). `fOwner` is written after the lock is taken and set to 0 before it is
// let go, so "am I the owner?" needs no lock: only this thread can have written its own number.
#include <Locker.h>
#include <cstring>

BLocker::BLocker(const char* name)
{
	strlcpy(fName, name == nullptr ? "" : name, sizeof fName);
}
BLocker::BLocker(const char* name, bool) : BLocker(name)
{
}
BLocker::BLocker(bool)
{
}

BLocker::~BLocker()
{
	const thread_id me = find_thread(nullptr);
	__atomic_store_n(&fGone, 1, __ATOMIC_RELEASE);
	if (atomic_get64(&fOwner) == me) {
		atomic_set64(&fOwner, 0);
		atomic_add(&fRequests, -1);
		benaphore_unlock(&fState);
	}
	// Each that waits gets the lock, sees that it is gone, and lets the next one have it.
	while (atomic_get(&fRequests) != 0) {
		(void)snooze(100);
	}
}

status_t BLocker::LockWithTimeout(bigtime_t timeout)
{
	const thread_id me = find_thread(nullptr);
	if (atomic_get64(&fOwner) == me) {
		fNesting++;
		return B_OK;
	}
	atomic_add(&fRequests, 1);
	const status_t status = timeout == B_INFINITE_TIMEOUT
	                            ? benaphore_lock_etc(&fState, 0, 0)
	                            : benaphore_lock_etc(&fState, B_RELATIVE_TIMEOUT, timeout);
	if (status == B_OK && __atomic_load_n(&fGone, __ATOMIC_ACQUIRE) == 0) {
		fNesting = 1;
		atomic_set64(&fOwner, me);
		return B_OK;
	}
	if (status == B_OK) {
		benaphore_unlock(&fState);
	}
	atomic_add(&fRequests, -1); // the last look at this object
	return status == B_OK ? B_BAD_VALUE : status;
}
bool BLocker::Lock()
{
	return LockWithTimeout(B_INFINITE_TIMEOUT) == B_OK;
}
void BLocker::Unlock()
{
	if (atomic_get64(&fOwner) == 0 || --fNesting > 0) {
		return;
	}
	atomic_set64(&fOwner, 0);
	atomic_add(&fRequests, -1);
	benaphore_unlock(&fState);
}

thread_id BLocker::LockingThread() const
{
	return atomic_get64(&fOwner);
}
bool BLocker::IsLocked() const
{
	return LockingThread() == find_thread(nullptr);
}
int32 BLocker::CountLocks() const
{
	return LockingThread() == 0 ? 0 : fNesting;
}
int32 BLocker::CountLockRequests() const
{
	return atomic_get(&fRequests);
}
