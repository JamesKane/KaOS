/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * BMessageQueue: messages in a row. A looper's shows every message that was posted to it. What
 * leaves it by NextMessage() is the caller's, and what is removed too.
 */
#ifndef _MESSAGE_QUEUE_H
#define _MESSAGE_QUEUE_H

#include <SupportDefs.h>

class BMessage;

namespace BPrivate {
class Queue;
}

class B_PUBLIC BMessageQueue
{
  public:
	BMessageQueue();
	explicit BMessageQueue(BPrivate::Queue* looper_s); /* libbe's */
	virtual ~BMessageQueue();                          /* deletes the messages */
	BMessageQueue(const BMessageQueue&) = delete;
	BMessageQueue& operator=(const BMessageQueue&) = delete;

	void AddMessage(BMessage* message); /* which is the queue's then */
	void RemoveMessage(BMessage* message);
	BMessage* NextMessage();
	bool IsNextMessage(const BMessage* message) const;

	int32 CountMessages() const;
	bool IsEmpty() const;
	BMessage* FindMessage(int32 index) const;
	BMessage* FindMessage(uint32 what, int32 index = 0) const;

	/* While it is held no message comes in, so not for long. */
	bool Lock();
	void Unlock();
	bool IsLocked() const;

  private:
	BPrivate::Queue* fQueue;
	bool fOwn;
};

#endif /* _MESSAGE_QUEUE_H */
