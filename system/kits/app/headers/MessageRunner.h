/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * BMessageRunner (LLD-04.3 §4.9): sends a message again and again. If the last one is still waiting
 * to be handled, the next is left out.
 */
#ifndef _MESSAGE_RUNNER_H
#define _MESSAGE_RUNNER_H

#include <Messenger.h>

namespace BPrivate {
struct Runner;
}

class B_PUBLIC BMessageRunner
{
  public:
	/* `count` times, or for ever if it is negative. An interval below 1 ms is 1 ms. */
	BMessageRunner(const BMessenger& target, const BMessage* message, bigtime_t interval,
	               int32 count = -1);
	BMessageRunner(const BMessenger& target, const BMessage& message, bigtime_t interval,
	               int32 count = -1);
	BMessageRunner(const BMessenger& target, const BMessage* message, bigtime_t interval,
	               int32 count, const BMessenger& reply_to);
	BMessageRunner(const BMessenger& target, const BMessage& message, bigtime_t interval,
	               int32 count, const BMessenger& reply_to);
	virtual ~BMessageRunner(); /* no more messages come */
	BMessageRunner(const BMessageRunner&) = delete;
	BMessageRunner& operator=(const BMessageRunner&) = delete;

	status_t InitCheck() const;
	/* B_BAD_VALUE once the last message was sent. */
	status_t SetInterval(bigtime_t interval);
	status_t SetCount(int32 count);
	status_t GetInfo(bigtime_t* interval, int32* count) const;

	/* Without an object to stop it with. */
	static status_t StartSending(const BMessenger& target, const BMessage* message,
	                             bigtime_t interval, int32 count);
	static status_t StartSending(const BMessenger& target, const BMessage* message,
	                             bigtime_t interval, int32 count, const BMessenger& reply_to);

  private:
	void Start(const BMessenger& target, const BMessage* message, bigtime_t interval, int32 count,
	           const BMessenger& reply_to);

	BPrivate::Runner* fRunner = nullptr;
	status_t fStatus = B_NO_INIT;
};

#endif /* _MESSAGE_RUNNER_H */
