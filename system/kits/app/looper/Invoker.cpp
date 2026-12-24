// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BInvoker.
#include <Handler.h>
#include <Invoker.h>
#include <Looper.h>
#include <Message.h>

struct BInvoker::Data {
	BMessage* message = nullptr;
	BMessenger target;
	BHandler* reply_to = nullptr;
	bigtime_t timeout = B_INFINITE_TIMEOUT;
	uint32 kind = 0; // of the notification that is being sent; 0: none
};

BInvoker::BInvoker() : fData(new Data)
{
}
BInvoker::BInvoker(BMessage* message, const BHandler* handler, const BLooper* looper)
    : fData(new Data{.message = message, .target = BMessenger(handler, looper)})
{
}
BInvoker::BInvoker(BMessage* message, const BMessenger& target)
    : fData(new Data{.message = message, .target = target})
{
}
BInvoker::~BInvoker()
{
	delete fData->message;
	delete fData;
}

status_t BInvoker::SetMessage(BMessage* message)
{
	if (message != fData->message) {
		delete fData->message;
		fData->message = message;
	}
	return B_OK;
}
BMessage* BInvoker::Message() const
{
	return fData->message;
}
uint32 BInvoker::Command() const
{
	return fData->message == nullptr ? 0 : fData->message->what;
}

status_t BInvoker::SetTarget(const BHandler* handler, const BLooper* looper)
{
	fData->target = BMessenger();
	return handler == nullptr && looper == nullptr ? B_OK : fData->target.SetTo(handler, looper);
}
status_t BInvoker::SetTarget(BMessenger messenger)
{
	fData->target = std::move(messenger);
	return B_OK;
}
bool BInvoker::IsTargetLocal() const
{
	return fData->target.IsTargetLocal();
}
BHandler* BInvoker::Target(BLooper** looper) const
{
	return fData->target.Target(looper);
}
BMessenger BInvoker::Messenger() const
{
	return fData->target;
}
status_t BInvoker::SetHandlerForReply(BHandler* handler)
{
	fData->reply_to = handler;
	return B_OK;
}
BHandler* BInvoker::HandlerForReply() const
{
	return fData->reply_to;
}

status_t BInvoker::Invoke(BMessage* message)
{
	bool notify = false;
	const uint32 kind = InvokeKind(&notify);
	const BMessage* const what = message == nullptr ? fData->message : message;
	const auto* const self = dynamic_cast<const BHandler*>(this);
	if (what == nullptr && (!notify || self == nullptr)) {
		return B_BAD_VALUE;
	}
	BMessage copy(kind);
	if (what != nullptr) {
		copy = *what;
	}
	(void)copy.AddInt64("when", system_time());
	(void)copy.AddPointer("source", self);
	if (self != nullptr) {
		(void)copy.AddMessenger("be:sender", BMessenger(self));
	}
	if (self != nullptr && self->IsWatched()) {
		const_cast<BHandler*>(self)->SendNotices(kind, &copy);
	}
	return what == nullptr ? B_OK
	                       : fData->target.SendMessage(&copy, fData->reply_to, fData->timeout);
}
status_t BInvoker::InvokeNotify(BMessage* message, uint32 kind)
{
	BeginInvokeNotify(kind);
	const status_t status = Invoke(message);
	EndInvokeNotify();
	return status;
}
status_t BInvoker::SetTimeout(bigtime_t timeout)
{
	fData->timeout = timeout;
	return B_OK;
}
bigtime_t BInvoker::Timeout() const
{
	return fData->timeout;
}
uint32 BInvoker::InvokeKind(bool* notify)
{
	if (notify != nullptr) {
		*notify = fData->kind != 0;
	}
	return fData->kind == 0 ? uint32(B_CONTROL_INVOKED) : fData->kind;
}
void BInvoker::BeginInvokeNotify(uint32 kind)
{
	fData->kind = kind;
}
void BInvoker::EndInvokeNotify()
{
	fData->kind = 0;
}
