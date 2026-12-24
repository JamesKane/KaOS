/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * BHandler (LLD-04.3): something that a looper gives messages to. Its calls are for a thread that
 * has the looper's lock.
 */
#ifndef _HANDLER_H
#define _HANDLER_H

#include <Archivable.h>
#include <Messenger.h>

class BList;
class BMessageFilter;

#define B_OBSERVE_WHAT_CHANGE "be:observe_change_what"
#define B_OBSERVE_ORIGINAL_WHAT "be:observe_orig_what"
#define B_OBSERVER_OBSERVE_ALL 0xffffffffU

namespace BPrivate {
struct HandlerData;
struct HandlerAccess;
} // namespace BPrivate

class B_PUBLIC BHandler : public BArchivable
{
  public:
	explicit BHandler(const char* name = nullptr);
	explicit BHandler(BMessage* archive);
	~BHandler() override; /* leaves its looper; its filters are deleted */
	BHandler(const BHandler&) = delete;
	BHandler& operator=(const BHandler&) = delete;
	static BArchivable* Instantiate(BMessage* archive);
	status_t Archive(BMessage* into, bool deep = true) const override;
	status_t Perform(perform_code code, void* argument) override;

	/* What it does not know it gives to the next handler. */
	virtual void MessageReceived(BMessage* message);

	BLooper* Looper() const;
	void SetName(const char* name);
	const char* Name() const;
	virtual void SetNextHandler(BHandler* handler); /* one of the same looper */
	BHandler* NextHandler() const;

	/* Those of a list are the handler's, and the list too. */
	virtual void AddFilter(BMessageFilter* filter);
	virtual bool RemoveFilter(BMessageFilter* filter);
	virtual void SetFilterList(BList* filters);
	BList* FilterList();

	/*
	 * Who handles the message, by its current specifier (LLD-04.5 §4.2): this one, or another of
	 * the same looper after PopSpecifier(). Null: it was answered or passed on.
	 */
	virtual BHandler* ResolveSpecifier(BMessage* message, int32 index, BMessage* specifier,
	                                   int32 form, const char* property);
	/* Adds "suites" and "messages" (a BPropertyInfo), and asks its base class to do so too. */
	virtual status_t GetSupportedSuites(BMessage* data);

	bool LockLooper();
	status_t LockLooperWithTimeout(bigtime_t timeout);
	void UnlockLooper();

	/* The target gets B_OBSERVER_NOTICE_CHANGE when `what` is told about. */
	status_t StartWatching(const BMessenger& target, uint32 what);
	status_t StartWatchingAll(const BMessenger& target);
	status_t StopWatching(const BMessenger& target, uint32 what);
	status_t StopWatchingAll(const BMessenger& target);
	/* `observer` watches this one; it must stop before it is deleted. */
	status_t StartWatching(BHandler* observer, uint32 what);
	status_t StartWatchingAll(BHandler* observer);
	status_t StopWatching(BHandler* observer, uint32 what);
	status_t StopWatchingAll(BHandler* observer);
	virtual void SendNotices(uint32 what, const BMessage* notice = nullptr);
	bool IsWatched() const;

  private:
	friend struct BPrivate::HandlerAccess;

	BPrivate::HandlerData* fData;
};

#endif /* _HANDLER_H */
