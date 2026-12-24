/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * BInvoker: a message and where it goes when something is invoked.
 */
#ifndef _INVOKER_H
#define _INVOKER_H

#include <AppDefs.h>
#include <Messenger.h>

class B_PUBLIC BInvoker
{
  public:
	BInvoker();
	BInvoker(BMessage* message, const BHandler* handler, const BLooper* looper = nullptr);
	BInvoker(BMessage* message, const BMessenger& target);
	virtual ~BInvoker();
	BInvoker(const BInvoker&) = delete;
	BInvoker& operator=(const BInvoker&) = delete;

	virtual status_t SetMessage(BMessage* message); /* which is the invoker's now */
	BMessage* Message() const;
	uint32 Command() const;

	virtual status_t SetTarget(const BHandler* handler, const BLooper* looper = nullptr);
	virtual status_t SetTarget(BMessenger messenger);
	bool IsTargetLocal() const;
	BHandler* Target(BLooper** looper = nullptr) const;
	BMessenger Messenger() const;
	virtual status_t SetHandlerForReply(BHandler* handler);
	BHandler* HandlerForReply() const;

	/* Sends a copy with "when", "source" and "be:sender". */
	virtual status_t Invoke(BMessage* message = nullptr);
	/* Tells the watchers of the handler that this invoker also is. */
	status_t InvokeNotify(BMessage* message, uint32 kind = B_CONTROL_INVOKED);
	status_t SetTimeout(bigtime_t timeout);
	bigtime_t Timeout() const;

  protected:
	uint32 InvokeKind(bool* notify = nullptr);
	void BeginInvokeNotify(uint32 kind = B_CONTROL_INVOKED);
	void EndInvokeNotify();

  private:
	struct Data;

	Data* fData;
};

#endif /* _INVOKER_H */
