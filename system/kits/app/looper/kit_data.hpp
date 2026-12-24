// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the classes of the Application Kit have behind their one pointer.
#pragma once

#include "core.hpp"

#include <Handler.h>
#include <List.h>
#include <Looper.h>
#include <MessageFilter.h>
#include <MessageQueue.h>
#include <String.h>
#include <vector>

#ifdef KAOS_BE_FLAW_NOEXCEPT // an exception would unwind the hook's frames before the crash report
#define KAOS_BE_DISPATCH noexcept
#else
#define KAOS_BE_DISPATCH
#endif

namespace BPrivate {

struct Watcher {
	uint32 what;
	BMessenger target; // or:
	const BHandler* handler;
	bool operator==(const Watcher& other) const = default;
};

struct HandlerData {
	uint32 token = 0;
	BString name;
	BLooper* looper = nullptr;
	BHandler* next = nullptr;
	BList* filters = nullptr;
	std::vector<Watcher> watchers;
};

struct LooperData {
	Ref<LooperCore> core;
	std::vector<BHandler*> handlers; // the first is the looper itself
	BHandler* preferred = nullptr;
	BList* common_filters = nullptr;
	BMessage* current = nullptr;
	BMessageQueue queue; // over the core's
	Sources sources;
	int32 priority;
	bool run_called = false;
	bool terminating = false;
	// For the way that the looper gives to who waits for its lock (§4.6).
	bool gives_way = false;
	uint32 passed = 0;

	LooperData(BLooper* looper, const char* name, int32 priority_, int32 capacity)
	    : core(Ref<LooperCore>::adopt(new LooperCore(looper, name, capacity))), queue(&core->queue),
	      priority(priority_)
	{
	}
};

struct HandlerAccess {
	static HandlerData& data(const BHandler& handler) { return *handler.fData; }
	static void set_looper(BHandler& handler, BLooper* looper); // null: none
	static void set_looper(BMessageFilter& filter, BLooper* looper);
	static filter_result apply(BMessageFilter& filter, BMessage& message, BHandler*& target);
	static bool concerns(const BMessageFilter& filter, const BMessage& message);
};

struct LooperAccess {
	static LooperData& data(const BLooper& looper) { return *looper.fLooper; }
	static status_t thread(void* looper);
	static void loop(BLooper& looper);
	static BMessage* next(BLooper& looper, bigtime_t timeout);
	static void drain(LooperData& d);
	static bool sleep(LooperData& d, Deadline deadline);
	static void dispatch(BLooper& looper, BMessage* message) KAOS_BE_DISPATCH;
	// By its specifiers, or null: it was answered or passed on, and may be gone (LLD-04.5 §4.2).
	static BHandler* resolved(BLooper& looper, BMessage* message, BHandler* target);
	static BHandler* filtered(BLooper& looper, BMessage& message, BHandler* target);
	static void ended(LooperCore& core);
};

// The caller has to have the looper's lock, if there is a looper.
void must_be_locked(const BLooper* looper, const char* call);
void delete_filters(BList*& filters);

// Scripts (LLD-04.5). What every handler can be asked; false: it is something else.
bool answer_script(BHandler& handler, BMessage& message);
void refuse_script(BMessage& message, status_t error, const char* text);

} // namespace BPrivate
