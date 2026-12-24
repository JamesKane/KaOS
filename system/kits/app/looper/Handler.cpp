// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BHandler, BMessageFilter, and watching (LLD-04.3 §4.10).
#include "kit_data.hpp"

#include <AppDefs.h>
#include <cstdio>
#include <new>

namespace BPrivate {

uint32 token_of(const BHandler& handler)
{
	return HandlerAccess::data(handler).token;
}
void must_be_locked(const BLooper* looper, const char* call)
{
	if (looper != nullptr && !looper->IsLocked()) {
		char text[160];
		(void)std::snprintf(text, sizeof text, "%s needs the lock of the looper", call);
		stop(text);
	}
}

void delete_filters(BList*& filters)
{
	for (int32 i = 0; filters != nullptr && i < filters->CountItems(); i++) {
		delete static_cast<BMessageFilter*>(filters->ItemAt(i));
	}
	delete std::exchange(filters, nullptr);
}

void HandlerAccess::set_looper(BHandler& handler, BLooper* looper)
{
	HandlerData& d = data(handler);
	d.looper = looper;
	set_token_looper(d.token, looper == nullptr ? nullptr : LooperAccess::data(*looper).core.get());
	for (int32 i = 0; d.filters != nullptr && i < d.filters->CountItems(); i++) {
		set_looper(*static_cast<BMessageFilter*>(d.filters->ItemAt(i)), looper);
	}
}

namespace {

constexpr uint32 kObserve = '_OBS';
constexpr uint32 kObserveNoMore = '_OBE';
constexpr const char* kObserveTarget = "be:observe_target";

} // namespace

} // namespace BPrivate

using namespace BPrivate;

BHandler::BHandler(const char* name) : fData(new HandlerData)
{
	fData->name = name;
	fData->token = new_token(this);
}
BHandler::BHandler(BMessage* archive) : BArchivable(archive), fData(new HandlerData)
{
	fData->name = archive == nullptr ? nullptr : archive->GetString("_name");
	fData->token = new_token(this);
}
BHandler::~BHandler()
{
	// Whoever deletes a handler of a running looper has its lock, or gets it here.
	if (BLooper* const looper = fData->looper; looper != this && LockLooper()) {
		(void)looper->RemoveHandler(this);
		looper->Unlock();
	}
	drop_token(fData->token);
	delete_filters(fData->filters);
	delete fData;
}
BArchivable* BHandler::Instantiate(BMessage* archive)
{
	return validate_instantiation(archive, "BHandler") ? new BHandler(archive) : nullptr;
}
status_t BHandler::Archive(BMessage* into, bool deep) const
{
	const status_t status = BArchivable::Archive(into, deep);
	return status == B_OK && !fData->name.IsEmpty() ? into->AddString("_name", fData->name)
	                                                : status;
}
status_t BHandler::Perform(perform_code code, void* argument)
{
	return BArchivable::Perform(code, argument);
}

void BHandler::MessageReceived(BMessage* message)
{
	if (message->what == kObserve || message->what == kObserveNoMore) {
		Watcher w{.what = uint32(message->GetInt32(B_OBSERVE_WHAT_CHANGE, -1)),
		          .target = {},
		          .handler = nullptr};
		if (message->FindMessenger(kObserveTarget, &w.target) == B_OK) {
			std::erase(fData->watchers, w);
			if (message->what == kObserve && w.target.IsValid()) {
				fData->watchers.push_back(std::move(w));
			}
			(void)message->SendReply(B_REPLY);
		}
		return;
	}
	if (answer_script(*this, *message)) {
		return;
	}
	if (fData->next != nullptr) {
		fData->next->MessageReceived(message);
	} else if (message->what != B_MESSAGE_NOT_UNDERSTOOD &&
	           (message->WasDropped() || message->HasSpecifiers())) {
		refuse_script(*message, B_BAD_SCRIPT_SYNTAX, "nobody here knows this command");
	}
}

BLooper* BHandler::Looper() const
{
	return fData->looper;
}
void BHandler::SetName(const char* name)
{
	fData->name = name;
}
const char* BHandler::Name() const
{
	return fData->name.IsEmpty() ? nullptr : fData->name.String();
}
void BHandler::SetNextHandler(BHandler* handler)
{
	if (fData->looper == nullptr) {
		stop("SetNextHandler() needs a handler that has a looper");
		return;
	}
	must_be_locked(fData->looper, "SetNextHandler()");
	if (handler != nullptr && handler->Looper() != fData->looper) {
		stop("SetNextHandler() needs a handler of the same looper");
		return;
	}
	fData->next = handler;
}
BHandler* BHandler::NextHandler() const
{
	return fData->next;
}

void BHandler::AddFilter(BMessageFilter* filter)
{
	must_be_locked(fData->looper, "AddFilter()");
	if (fData->filters == nullptr) {
		fData->filters = new BList;
	}
	if (fData->filters->AddItem(filter)) {
		HandlerAccess::set_looper(*filter, fData->looper);
	}
}
bool BHandler::RemoveFilter(BMessageFilter* filter)
{
	must_be_locked(fData->looper, "RemoveFilter()");
	if (fData->filters == nullptr || !fData->filters->RemoveItem(filter)) {
		return false;
	}
	HandlerAccess::set_looper(*filter, nullptr);
	return true;
}
void BHandler::SetFilterList(BList* filters)
{
	must_be_locked(fData->looper, "SetFilterList()");
	if (filters != fData->filters) {
		delete_filters(fData->filters);
		fData->filters = filters;
		HandlerAccess::set_looper(*this, fData->looper);
	}
}
BList* BHandler::FilterList()
{
	return fData->filters;
}

// The handler may change its looper while this one waits: BeOS asks to look again.
status_t BHandler::LockLooperWithTimeout(bigtime_t timeout)
{
	BLooper* const looper = fData->looper;
	const Ref<LooperCore> core = looper == nullptr ? Ref<LooperCore>() : core_of(looper);
	if (!core) {
		return B_BAD_VALUE;
	}
	const status_t status = core->lock(timeout, __builtin_return_address(0));
	if (status == B_OK && fData->looper != looper) {
		core->unlock();
		return B_MISMATCHED_VALUES;
	}
	return status;
}
bool BHandler::LockLooper()
{
	for (;;) {
		const status_t status = LockLooperWithTimeout(B_INFINITE_TIMEOUT);
		if (status != B_MISMATCHED_VALUES) {
			return status == B_OK;
		}
	}
}
void BHandler::UnlockLooper()
{
	must_be_locked(fData->looper, "UnlockLooper()");
	fData->looper->Unlock();
}

// ---- Watching -----------------------------------------------------------------------------------

namespace {

status_t watch(uint32 code, const BMessenger& target, const BHandler* self, uint32 what)
{
	BMessage message(code);
	status_t status = message.AddMessenger(kObserveTarget, BMessenger(self));
	if (status == B_OK) {
		status = message.AddInt32(B_OBSERVE_WHAT_CHANGE, int32(what));
	}
	return status == B_OK ? target.SendMessage(&message, BMessenger()) : status;
}

} // namespace

status_t BHandler::StartWatching(const BMessenger& target, uint32 what)
{
	return watch(kObserve, target, this, what);
}
status_t BHandler::StartWatchingAll(const BMessenger& target)
{
	return StartWatching(target, B_OBSERVER_OBSERVE_ALL);
}
status_t BHandler::StopWatching(const BMessenger& target, uint32 what)
{
	return watch(kObserveNoMore, target, this, what);
}
status_t BHandler::StopWatchingAll(const BMessenger& target)
{
	return StopWatching(target, B_OBSERVER_OBSERVE_ALL);
}
status_t BHandler::StartWatching(BHandler* observer, uint32 what)
{
	if (observer == nullptr) {
		return B_BAD_VALUE;
	}
	must_be_locked(fData->looper, "StartWatching()");
	(void)StopWatching(observer, what);
	fData->watchers.push_back({.what = what, .target = {}, .handler = observer});
	return B_OK;
}
status_t BHandler::StartWatchingAll(BHandler* observer)
{
	return StartWatching(observer, B_OBSERVER_OBSERVE_ALL);
}
status_t BHandler::StopWatching(BHandler* observer, uint32 what)
{
	must_be_locked(fData->looper, "StopWatching()");
	const Watcher w{.what = what, .target = {}, .handler = observer};
	return std::erase(fData->watchers, w) == 0 ? B_BAD_HANDLER : B_OK;
}
status_t BHandler::StopWatchingAll(BHandler* observer)
{
	return StopWatching(observer, B_OBSERVER_OBSERVE_ALL);
}
void BHandler::SendNotices(uint32 what, const BMessage* notice)
{
	if (fData->watchers.empty()) {
		return;
	}
	BMessage message;
	if (notice != nullptr) {
		message = *notice;
		(void)message.SetInt32(B_OBSERVE_ORIGINAL_WHAT, int32(notice->what));
	}
	message.what = B_OBSERVER_NOTICE_CHANGE;
	(void)message.SetInt32(B_OBSERVE_WHAT_CHANGE, int32(what));
	std::erase_if(fData->watchers, [&](const Watcher& w) {
		if (w.what != what && w.what != B_OBSERVER_OBSERVE_ALL) {
			return false;
		}
		// One that is full misses it; one that is gone is not asked again.
		const BMessenger to = w.handler == nullptr ? w.target : BMessenger(w.handler);
		return to.SendMessage(&message, BMessenger(), 0) == B_BAD_PORT_ID && w.handler == nullptr;
	});
}
bool BHandler::IsWatched() const
{
	return !fData->watchers.empty();
}

// ---- BMessageFilter -----------------------------------------------------------------------------

struct BMessageFilter::Data {
	message_delivery delivery = B_ANY_DELIVERY;
	message_source source = B_ANY_SOURCE;
	uint32 what = 0;
	bool any = false;
	filter_hook hook = nullptr;
	BLooper* looper = nullptr;
};

namespace BPrivate {

void HandlerAccess::set_looper(BMessageFilter& filter, BLooper* looper)
{
	filter.fData->looper = looper;
}
bool HandlerAccess::concerns(const BMessageFilter& filter, const BMessage& message)
{
	const auto& d = *filter.fData;
	if (!d.any && d.what != message.what) {
		return false;
	}
	if (d.delivery != B_ANY_DELIVERY &&
	    message.WasDropped() != (d.delivery == B_DROPPED_DELIVERY)) {
		return false;
	}
	return d.source == B_ANY_SOURCE || message.IsSourceRemote() == (d.source == B_REMOTE_SOURCE);
}
filter_result HandlerAccess::apply(BMessageFilter& filter, BMessage& message, BHandler*& target)
{
	const filter_hook hook = filter.fData->hook;
	return hook != nullptr ? hook(&message, &target, &filter) : filter.Filter(&message, &target);
}

} // namespace BPrivate

BMessageFilter::BMessageFilter(uint32 what, filter_hook hook)
    : fData(new Data{.what = what, .hook = hook})
{
}
BMessageFilter::BMessageFilter(message_delivery delivery, message_source source, filter_hook hook)
    : fData(new Data{.delivery = delivery, .source = source, .any = true, .hook = hook})
{
}
BMessageFilter::BMessageFilter(message_delivery delivery, message_source source, uint32 what,
                               filter_hook hook)
    : fData(new Data{.delivery = delivery, .source = source, .what = what, .hook = hook})
{
}
BMessageFilter::BMessageFilter(const BMessageFilter& other) : fData(new Data(*other.fData))
{
	fData->looper = nullptr;
}
BMessageFilter::~BMessageFilter()
{
	delete fData;
}
BMessageFilter& BMessageFilter::operator=(const BMessageFilter& other)
{
	if (this != &other) {
		BLooper* const looper = fData->looper;
		*fData = *other.fData;
		fData->looper = looper;
	}
	return *this;
}
filter_result BMessageFilter::Filter(BMessage*, BHandler**)
{
	return B_DISPATCH_MESSAGE;
}
message_delivery BMessageFilter::MessageDelivery() const
{
	return fData->delivery;
}
message_source BMessageFilter::MessageSource() const
{
	return fData->source;
}
uint32 BMessageFilter::Command() const
{
	return fData->what;
}
bool BMessageFilter::FiltersAnyCommand() const
{
	return fData->any;
}
BLooper* BMessageFilter::Looper() const
{
	return fData->looper;
}
