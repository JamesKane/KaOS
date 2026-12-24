// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Scripts (LLD-04.5): how a message finds its handler, and the suites of handlers, loopers and the
// application. All of it runs in the looper's thread, with its lock held.
#include "kit_data.hpp"

#include <AppDefs.h>
#include <Application.h>
#include <PropertyInfo.h>
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace BPrivate {

namespace {

constexpr int kSteps = 64; // of handlers that one message may be sent through

// Nobody is waited for: who asked may be a stranger.
void answer(BMessage& message, BMessage& reply)
{
	(void)message.SendReply(&reply, BMessenger(), 0);
}
void answer(BMessage& message, BMessage& reply, status_t status)
{
	if (status == B_OK) {
		status = reply.AddInt32("error", B_OK);
	}
	if (status == B_OK) {
		answer(message, reply);
	} else {
		refuse_script(message, status, "the answer cannot be made");
	}
}

// Who came by a grant for scripts gets one again; nobody else does (§4.4).
BMessenger for_asker(const BMessage& question, LooperCore& core, uint32 token)
{
	const Delivered* const d = delivery_of(question);
	const bool may = (d != nullptr && d->by_script) || kLooperFlaws.script_always;
	return MessengerAccess::messenger(Ref<Target>::adopt(
	    new LocalTarget(Ref<LooperCore>::share(&core), token, 0, may ? uint32{kScript} : 0)));
}
BMessenger for_asker(const BMessage& question, const BHandler& handler)
{
	return for_asker(question, *LooperAccess::data(*handler.Looper()).core, token_of(handler));
}

// The current message goes to another looper with what it owes: a copy would not owe the answer.
status_t forward(BLooper& from, BMessage* message, LooperCore& to, uint32 token)
{
	LooperData& d = LooperAccess::data(from);
	Delivered& delivery = *delivery_of(*message);
	delivery.token = token;
	if (kLooperFlaws.copy_sent_on) {
		return to.queue.append(new BMessage(*message), true);
	}
	if (delivery.debt != nullptr) {
		delivery.debt->let_out(); // the asker does not wait for this looper any more
	}
	d.current = nullptr;
	const status_t status = to.queue.append(message, true);
	if (status != B_OK) {
		d.current = message;
	}
	return status;
}

const property_info kHandlerProperties[] = {
    {.name = "Suites",
	 .commands = {B_GET_PROPERTY},
	 .specifiers = {B_DIRECT_SPECIFIER},
	 .ctypes = {{.pairs = {{"suites", B_STRING_TYPE}, {"messages", B_PROPERTY_INFO_TYPE}}}}},
    {.name = "Messenger",
	 .commands = {B_GET_PROPERTY},
	 .specifiers = {B_DIRECT_SPECIFIER},
	 .types = {B_MESSENGER_TYPE}},
    {.name = "InternalName",
	 .commands = {B_GET_PROPERTY},
	 .specifiers = {B_DIRECT_SPECIFIER},
	 .types = {B_STRING_TYPE}},
    {}};

const property_info kLooperProperties[] = {
    {.name = "Handler", .specifiers = {B_INDEX_SPECIFIER, B_REVERSE_INDEX_SPECIFIER}},
    {.name = "Handler",
	 .commands = {B_COUNT_PROPERTIES},
	 .specifiers = {B_DIRECT_SPECIFIER},
	 .types = {B_INT32_TYPE}},
    {.name = "Handlers",
	 .commands = {B_GET_PROPERTY},
	 .specifiers = {B_DIRECT_SPECIFIER},
	 .types = {B_MESSENGER_TYPE}},
    {}};
constexpr int32 kLooperOnTheWay = 0; // the first row passes the message on

const property_info kApplicationProperties[] = {
    {.name = "Looper",
	 .specifiers = {B_INDEX_SPECIFIER, B_REVERSE_INDEX_SPECIFIER, B_NAME_SPECIFIER,
	                B_ID_SPECIFIER}},
    {.name = "Looper",
	 .commands = {B_COUNT_PROPERTIES},
	 .specifiers = {B_DIRECT_SPECIFIER},
	 .types = {B_INT32_TYPE}},
    {.name = "Loopers",
	 .commands = {B_GET_PROPERTY},
	 .specifiers = {B_DIRECT_SPECIFIER},
	 .types = {B_MESSENGER_TYPE}},
    {.name = "Name",
	 .commands = {B_GET_PROPERTY},
	 .specifiers = {B_DIRECT_SPECIFIER},
	 .types = {B_STRING_TYPE}},
    {}};
constexpr int32 kApplicationOnTheWay = 0;

int32 match(const property_info* table, BMessage* message, int32 index, BMessage* specifier,
            int32 form, const char* property)
{
	return BPropertyInfo(table).FindMatch(message, index, specifier, form, property);
}
status_t add_suite(BMessage* data, const char* suite, const property_info* table)
{
	if (data == nullptr) {
		return B_BAD_VALUE;
	}
	const BPropertyInfo info(table);
	const status_t status = data->AddString("suites", suite);
	return status == B_OK ? data->AddFlat("messages", &info) : status;
}

// The property that a command for this handler itself is about, or null. It lies in `specifier`.
const char* property_of(const BMessage& message, BMessage& specifier)
{
	const char* property = nullptr;
	int32 index = 0;
	int32 form = 0;
	return message.GetCurrentSpecifier(&index, &specifier, &form, &property) == B_OK &&
	               index == 0 && form == B_DIRECT_SPECIFIER
	           ? property
			   : nullptr;
}
bool is(const char* property, const char* name)
{
	return property != nullptr && std::strcmp(property, name) == 0;
}

// "index" of an I or R specifier among `count`, or an error.
status_t index_of(const BMessage& specifier, int32 form, int32 count, int32& index)
{
	if (specifier.FindInt32("index", &index) != B_OK) {
		return B_BAD_SCRIPT_SYNTAX;
	}
	if (index < 0 || index > count) {
		return B_BAD_INDEX;
	}
	if (form == B_REVERSE_INDEX_SPECIFIER) {
		index = count - index;
	}
	return index < count ? B_OK : B_BAD_INDEX;
}

} // namespace

void refuse_script(BMessage& message, status_t error, const char* text)
{
	BMessage reply(B_MESSAGE_NOT_UNDERSTOOD);
	(void)reply.AddInt32("error", error);
	(void)reply.AddString("message", text);
	answer(message, reply);
}

bool answer_script(BHandler& handler, BMessage& message)
{
	BMessage reply(B_REPLY);
	if (message.what == B_GET_SUPPORTED_SUITES) {
		answer(message, reply, handler.GetSupportedSuites(&reply));
		return true;
	}
	if (message.what != B_GET_PROPERTY || handler.Looper() == nullptr) {
		return false;
	}
	BMessage specifier;
	int32 left = 0;
	const char* const property = property_of(message, specifier);
	const bool itself = property == nullptr && message.GetCurrentSpecifier(&left) != B_OK;
	if (is(property, "Suites")) {
		answer(message, reply, handler.GetSupportedSuites(&reply));
	} else if (itself || is(property, "Messenger")) {
		answer(message, reply, reply.AddMessenger("result", for_asker(message, handler)));
	} else if (is(property, "InternalName")) {
		const char* const name = handler.Name();
		answer(message, reply, reply.AddString("result", name == nullptr ? "" : name));
	} else {
		return false;
	}
	return true;
}

BHandler* LooperAccess::resolved(BLooper& looper, BMessage* message, BHandler* target)
{
	int32 before = -1;
	for (int step = 0; step < kSteps || kLooperFlaws.no_limit; step++) {
		const MessageData* const data = MessageAccess::data(*message);
		if (data == nullptr || data->specifier < 0 || data->specifier == before) {
			return target; // nothing is left, or the handler keeps it
		}
		BMessage specifier;
		int32 index = 0;
		int32 form = 0;
		const char* property = nullptr;
		const status_t status = message->GetCurrentSpecifier(&index, &specifier, &form, &property);
		if (status != B_OK) {
			refuse_script(*message, status, "a specifier is not in its form");
			return nullptr;
		}
		BHandler* const next = target->ResolveSpecifier(message, index, &specifier, form, property);
		if (next == nullptr || LooperAccess::data(looper).current != message) {
			return nullptr;
		}
		if (next->Looper() != &looper) {
			report("ResolveSpecifier() chose a handler of another looper");
			return nullptr;
		}
		before = next == target ? index : -1;
		target = next;
	}
	refuse_script(*message, B_BAD_SCRIPT_SYNTAX, "handlers send the message back and forth");
	return nullptr;
}

} // namespace BPrivate

using namespace BPrivate;

// ---- suite/vnd.Be-handler -----------------------------------------------------------------------

BHandler* BHandler::ResolveSpecifier(BMessage* message, int32 index, BMessage* specifier,
                                     int32 form, const char* property)
{
	if (match(kHandlerProperties, message, index, specifier, form, property) >= 0) {
		return this;
	}
	refuse_script(*message, B_BAD_SCRIPT_SYNTAX,
	              "there is no such property, or not for this command");
	return nullptr;
}
status_t BHandler::GetSupportedSuites(BMessage* data)
{
	return add_suite(data, "suite/vnd.Be-handler", kHandlerProperties);
}

// ---- suite/vnd.Be-looper ------------------------------------------------------------------------

BHandler* BLooper::ResolveSpecifier(BMessage* message, int32 index, BMessage* specifier, int32 form,
                                    const char* property)
{
	const int32 row = match(kLooperProperties, message, index, specifier, form, property);
	if (row < 0) {
		return BHandler::ResolveSpecifier(message, index, specifier, form, property);
	}
	if (row != kLooperOnTheWay) {
		return this;
	}
	int32 at = 0;
	const status_t status = index_of(*specifier, form, CountHandlers(), at);
	if (status != B_OK) {
		refuse_script(*message, status, "there is no such handler");
		return nullptr;
	}
	(void)message->PopSpecifier();
	return HandlerAt(at);
}
status_t BLooper::GetSupportedSuites(BMessage* data)
{
	const status_t status = add_suite(data, "suite/vnd.Be-looper", kLooperProperties);
	return status == B_OK ? BHandler::GetSupportedSuites(data) : status;
}
void BLooper::MessageReceived(BMessage* message)
{
	BMessage specifier;
	const char* const property = property_of(*message, specifier);
	BMessage reply(B_REPLY);
	if (message->what == B_COUNT_PROPERTIES && is(property, "Handler")) {
		answer(*message, reply, reply.AddInt32("result", CountHandlers()));
	} else if (message->what == B_GET_PROPERTY && is(property, "Handlers")) {
		status_t status = B_OK;
		for (int32 i = 0; status == B_OK && i < CountHandlers(); i++) {
			status = reply.AddMessenger("result", for_asker(*message, *HandlerAt(i)));
		}
		answer(*message, reply, status);
	} else {
		BHandler::MessageReceived(message);
	}
}

// ---- suite/vnd.Be-application -------------------------------------------------------------------

// Windows come with the Interface Kit.
BHandler* BApplication::ResolveSpecifier(BMessage* message, int32 index, BMessage* specifier,
                                         int32 form, const char* property)
{
	const int32 row = match(kApplicationProperties, message, index, specifier, form, property);
	if (row < 0) {
		return BLooper::ResolveSpecifier(message, index, specifier, form, property);
	}
	if (row != kApplicationOnTheWay) {
		return this;
	}
	const std::vector<Ref<LooperCore>> all = all_loopers();
	auto found = all.end();
	status_t status = B_NAME_NOT_FOUND;
	if (form == B_NAME_SPECIFIER) {
		const char* const name = specifier->GetString("name", "");
		found = std::ranges::find_if(
		    all, [&](const Ref<LooperCore>& core) { return std::strcmp(core->name, name) == 0; });
	} else if (form == B_ID_SPECIFIER) {
		const auto id = uint32(specifier->GetInt32("id", 0));
		found = std::ranges::find(all, id, [](const Ref<LooperCore>& core) { return core->token; });
	} else {
		int32 at = 0;
		status = index_of(*specifier, form, int32(all.size()), at);
		if (status == B_OK) {
			found = all.begin() + at;
		}
	}
	if (found == all.end()) {
		refuse_script(*message, status, "there is no such looper");
		return nullptr;
	}
	(void)message->PopSpecifier();
	LooperCore& core = **found;
	if (&core == LooperAccess::data(*this).core.get()) {
		return this;
	}
	// If it has quit meanwhile, who waits gets B_NO_REPLY.
	(void)forward(*this, message, core, core.token);
	return nullptr;
}
status_t BApplication::GetSupportedSuites(BMessage* data)
{
	const status_t status = add_suite(data, "suite/vnd.Be-application", kApplicationProperties);
	return status == B_OK ? BLooper::GetSupportedSuites(data) : status;
}
void BApplication::MessageReceived(BMessage* message)
{
	BMessage specifier;
	const char* const property = property_of(*message, specifier);
	BMessage reply(B_REPLY);
	if (message->what == B_COUNT_PROPERTIES && is(property, "Looper")) {
		answer(*message, reply, reply.AddInt32("result", CountLoopers()));
	} else if (message->what == B_GET_PROPERTY && is(property, "Loopers")) {
		status_t status = B_OK;
		for (const Ref<LooperCore>& core : all_loopers()) {
			if (status == B_OK) {
				status = reply.AddMessenger("result", for_asker(*message, *core, core->token));
			}
		}
		answer(*message, reply, status);
	} else if (message->what == B_GET_PROPERTY && is(property, "Name")) {
		answer(*message, reply, reply.AddString("result", Name()));
	} else {
		BLooper::MessageReceived(message);
	}
}
