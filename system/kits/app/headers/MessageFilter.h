/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * BMessageFilter: sees messages before their handler does.
 */
#ifndef _MESSAGE_FILTER_H
#define _MESSAGE_FILTER_H

#include <Handler.h>

enum filter_result { B_SKIP_MESSAGE, B_DISPATCH_MESSAGE };
enum message_delivery { B_ANY_DELIVERY, B_DROPPED_DELIVERY, B_PROGRAMMED_DELIVERY };
enum message_source { B_ANY_SOURCE, B_REMOTE_SOURCE, B_LOCAL_SOURCE };

/* May change *target to another handler of the same looper. */
typedef filter_result (*filter_hook)(BMessage* message, BHandler** target, BMessageFilter* filter);

class B_PUBLIC BMessageFilter
{
  public:
	explicit BMessageFilter(uint32 what, filter_hook hook = nullptr);
	BMessageFilter(message_delivery delivery, message_source source, filter_hook hook = nullptr);
	BMessageFilter(message_delivery delivery, message_source source, uint32 what,
	               filter_hook hook = nullptr);
	BMessageFilter(const BMessageFilter& other); /* belongs to no looper yet */
	virtual ~BMessageFilter();
	BMessageFilter& operator=(const BMessageFilter& other);

	/* Not called if there is a hook. */
	virtual filter_result Filter(BMessage* message, BHandler** target);

	message_delivery MessageDelivery() const;
	message_source MessageSource() const;
	uint32 Command() const;
	bool FiltersAnyCommand() const;
	BLooper* Looper() const;

  private:
	friend struct BPrivate::HandlerAccess;
	struct Data;

	Data* fData;
};

#endif /* _MESSAGE_FILTER_H */
