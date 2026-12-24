/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * BLooper (LLD-04.3): a thread that takes messages out of a queue and gives them to handlers, one
 * at a time, with its lock held. It is made with `new`, locked by its maker until Run().
 */
#ifndef _LOOPER_H
#define _LOOPER_H

#include <Handler.h>

class BMessageQueue;

namespace BPrivate {
struct LooperData;
struct LooperAccess;
} // namespace BPrivate

/* How many messages from other teams may wait here. Posts of this team are not counted. */
#define B_LOOPER_PORT_DEFAULT_CAPACITY 200

class B_PUBLIC BLooper : public BHandler
{
  public:
	explicit BLooper(const char* name = nullptr, int32 priority = B_NORMAL_PRIORITY,
	                 int32 capacity = B_LOOPER_PORT_DEFAULT_CAPACITY);
	explicit BLooper(BMessage* archive);
	~BLooper() override; /* by Quit(); by `delete` only before Run() */
	static BArchivable* Instantiate(BMessage* archive);
	status_t Archive(BMessage* into, bool deep = true) const override;
	status_t Perform(perform_code code, void* argument) override;

	/* The message is copied, and nothing waits. Without a handler: the preferred one. */
	status_t PostMessage(uint32 command);
	status_t PostMessage(BMessage* message);
	status_t PostMessage(uint32 command, BHandler* handler, BHandler* reply_to = nullptr);
	status_t PostMessage(BMessage* message, BHandler* handler, BHandler* reply_to = nullptr);

	virtual void DispatchMessage(BMessage* message, BHandler* handler);
	void MessageReceived(BMessage* message) override;
	BHandler* ResolveSpecifier(BMessage* message, int32 index, BMessage* specifier, int32 form,
	                           const char* property) override;
	status_t GetSupportedSuites(BMessage* data) override;
	BMessage* CurrentMessage() const;
	BMessage* DetachCurrentMessage(); /* it is the caller's now */
	BMessageQueue* MessageQueue() const;
	bool IsMessageWaiting() const;

	void AddHandler(BHandler* handler);
	bool RemoveHandler(BHandler* handler);
	int32 CountHandlers() const;
	BHandler* HandlerAt(int32 index) const; /* 0 is the looper */
	int32 IndexOf(BHandler* handler) const;
	BHandler* PreferredHandler() const;
	void SetPreferredHandler(BHandler* handler);

	virtual thread_id Run();
	void Loop(); /* on this thread */
	/*
	 * With the lock held. The looper is gone afterwards; if this is its own thread, the call does
	 * not return, else it waits until what was posted before is handled.
	 */
	virtual void Quit();
	virtual bool QuitRequested();

	/* False: there is no looper at this address any more. */
	bool Lock();
	void Unlock();
	status_t LockWithTimeout(bigtime_t timeout);
	bool IsLocked() const; /* by this thread */
	thread_id LockingThread() const;
	int32 CountLocks() const;
	int32 CountLockRequests() const;
	void lock() { (void)Lock(); } /* for std::scoped_lock */
	bool try_lock() { return LockWithTimeout(0) == B_OK; }
	void unlock() { Unlock(); }

	thread_id Thread() const;
	team_id Team() const;
	static BLooper* LooperForThread(thread_id thread);

	/* For every message of this looper, before the handler's own filters. */
	virtual void AddCommonFilter(BMessageFilter* filter);
	virtual bool RemoveCommonFilter(BMessageFilter* filter);
	virtual void SetCommonFilterList(BList* filters);
	BList* CommonFilterList() const;

  protected:
	BMessage* MessageFromPort(bigtime_t timeout = B_INFINITE_TIMEOUT); /* for a loop of one's own */

  private:
	friend struct BPrivate::LooperAccess;

	BPrivate::LooperData* fLooper;
};

#endif /* _LOOPER_H */
