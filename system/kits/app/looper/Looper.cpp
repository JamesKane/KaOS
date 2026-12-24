// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BLooper and BMessageQueue (LLD-04.3 §4.3 to §4.6, §4.11). From the thread's first function to a
// handler nothing catches and nothing is noexcept: an exception that gets out ends the team where
// it was thrown, with the stack as it was (§4.5).
#include "kit_data.hpp"

#include <AppDefs.h>
#include <algorithm>

namespace BPrivate {

namespace {

#ifndef KAOS_BE_SOURCES_SOFT // a test's: fewer
#define KAOS_BE_SOURCES_SOFT 1024
#endif
constexpr size_t kSourcesSoft = KAOS_BE_SOURCES_SOFT; // LLD-04.2 §4.9
constexpr bigtime_t kReclaim = 2'000'000;

} // namespace

// ---- The loop -----------------------------------------------------------------------------------

void LooperAccess::drain(LooperData& d)
{
	LooperCore& core = *d.core;
	std::vector<std::unique_ptr<Source>> fresh;
	std::vector<Source*> gone;
	{
		const std::scoped_lock hold(core.queue.lock);
		fresh.swap(core.new_sources);
		gone.swap(core.gone_sources);
	}
	for (auto& s : fresh) {
		d.sources.add(std::move(s));
		if (d.sources.size() > kSourcesSoft) {
			(void)d.sources.take_one_back(system_time() - kReclaim);
		}
	}
	for (Source* const s : gone) {
		d.sources.gone(s);
	}
	// The queue shows what is there, but a fast peer does not keep the looper from its work, and
	// a full one leaves the rest where it is: the senders wait there.
	for (uint32 n = 0; n < kDrainMax && d.sources.active() && core.queue.room(); n++) {
		BMessage* message = nullptr;
		d.sources.take_one(message);
		if (message != nullptr && core.queue.append(message, true) != B_OK) {
			delete message;
		}
	}
}

// False: the time is over.
bool LooperAccess::sleep(LooperData& d, Deadline deadline)
{
	LooperCore& core = *d.core;
	if (d.sources.active()) {
		return true;
	}
	if (!fall_asleep<KitWorld, std::scoped_lock<BLocker>>(core.queue.lock, core.queue.asleep, [&] {
		    return core.queue.count != 0 || !core.new_sources.empty() || !core.gone_sources.empty();
	    })) {
		return true;
	}
	if (kLooperFlaws.arm_all) {
		d.sources.arm_again();
	}
	const uint64 bits = signal_wait(core.signal, deadline);
	{
		const std::scoped_lock hold(core.queue.lock);
		core.queue.asleep = 0;
	}
	d.sources.rang(bits);
	return bits != 0;
}

BMessage* LooperAccess::next(BLooper& looper, bigtime_t timeout)
{
	LooperData& d = data(looper);
	const Deadline deadline = deadline_in(timeout);
	for (bool again = true;;) {
		drain(d);
		if (BMessage* const message = d.core->queue.take()) {
			return message;
		}
		if (!again) {
			return nullptr;
		}
		again = sleep(d, deadline);
	}
}

BHandler* LooperAccess::filtered(BLooper& looper, BMessage& message, BHandler* target)
{
	const auto through = [&](const BList* filters) {
		for (int32 i = 0; filters != nullptr && target != nullptr && i < filters->CountItems();
		     i++) {
			auto& filter = *static_cast<BMessageFilter*>(filters->ItemAt(i));
			if (HandlerAccess::concerns(filter, message) &&
			    HandlerAccess::apply(filter, message, target) == B_SKIP_MESSAGE) {
				target = nullptr;
			}
		}
		if (target != nullptr && target->Looper() != &looper) {
			stop("a filter chose a handler of another looper");
			target = nullptr;
		}
	};
	through(data(looper).common_filters);
	for (const BHandler* before = nullptr; target != nullptr && target != before;) {
		before = target;
		through(HandlerAccess::data(*target).filters);
	}
	return target;
}

// With the lock held.
void LooperAccess::dispatch(BLooper& looper, BMessage* message) KAOS_BE_DISPATCH
{
	LooperData& d = data(looper);
	d.current = message;
	const Delivered* const from = delivery_of(*message);
	const uint32 token = from == nullptr ? kPreferredToken : from->token;
	BHandler* handler = handler_of(token, *d.core);
	if (token == kPreferredToken) {
		handler = d.preferred == nullptr ? &looper : d.preferred;
	}
	if (message->what == _QUIT_ && handler == &looper) {
		d.terminating = true;
		return;
	}
	if (handler != nullptr) {
		handler = resolved(looper, message, handler);
	}
	if (handler != nullptr) {
		handler = filtered(looper, *message, handler);
	}
	if (handler != nullptr) {
		looper.DispatchMessage(message, handler);
	}
}

// Comes back with the lock held.
void LooperAccess::loop(BLooper& looper)
{
	LooperData& d = data(looper);
	FairLock& fair = d.core->fair;
	for (;;) {
		BMessage* const message = next(looper, B_INFINITE_TIMEOUT);
		if (message == nullptr) {
			continue;
		}
		if (std::exchange(d.gives_way, false)) {
			__atomic_store_n(&fair.looper_waits, 1, __ATOMIC_SEQ_CST);
			(void)word_wait(&fair.passed, d.passed, deadline_in(kGiveWay));
			__atomic_store_n(&fair.looper_waits, 0, __ATOMIC_SEQ_CST);
		}
		(void)d.core->lock(B_INFINITE_TIMEOUT, __builtin_return_address(0));
		dispatch(looper, message);
		BMessage* const done = std::exchange(d.current, nullptr);
		if (d.terminating) {
			delete done;
			return;
		}
		d.passed = __atomic_load_n(&fair.passed, __ATOMIC_SEQ_CST);
		d.gives_way = !kLooperFlaws.no_way && __atomic_load_n(&fair.waiters, __ATOMIC_SEQ_CST) != 0;
		(void)d.core->unlock_fully();
		delete done; // who waits for an answer that was not given gets B_NO_REPLY
	}
}

void LooperAccess::ended(LooperCore& core)
{
	__atomic_store_n(&core.ended, 1, __ATOMIC_RELEASE);
	__atomic_store_n(&core.wait.ended, 1, __ATOMIC_RELEASE);
	word_wake_all(&core.ended);
}

status_t LooperAccess::thread(void* argument)
{
	auto* const looper = static_cast<BLooper*>(argument);
	LooperCore* const core = data(*looper).core.get();
	core->hold();
	loop(*looper);
	delete looper;
	ended(*core);
	core->let_go();
	return B_OK;
}

} // namespace BPrivate

using namespace BPrivate;

// ---- BLooper ------------------------------------------------------------------------------------

BLooper::BLooper(const char* name, int32 priority, int32 capacity)
    : BHandler(name), fLooper(new LooperData(this, name, priority, capacity))
{
	fLooper->handlers.push_back(this);
	fLooper->core->token = token_of(*this);
	HandlerAccess::set_looper(*this, this);
	enlist(*fLooper->core);
	(void)Lock(); // until Run()
}
BLooper::BLooper(BMessage* archive)
    : BHandler(archive),
      fLooper(new LooperData(
          this, Name(),
          archive == nullptr ? B_NORMAL_PRIORITY : archive->GetInt32("_prio", B_NORMAL_PRIORITY),
          archive == nullptr ? B_LOOPER_PORT_DEFAULT_CAPACITY
		                     : archive->GetInt32("_port_cap", B_LOOPER_PORT_DEFAULT_CAPACITY)))
{
	fLooper->handlers.push_back(this);
	fLooper->core->token = token_of(*this);
	HandlerAccess::set_looper(*this, this);
	enlist(*fLooper->core);
	(void)Lock();
}
BLooper::~BLooper()
{
	LooperData& d = *fLooper;
	if (d.run_called && !d.terminating) {
		stop("a looper that runs is ended with Quit(), not with delete");
	}
	const Ref<LooperCore> core = d.core;
	(void)core->lock(B_INFINITE_TIMEOUT, __builtin_return_address(0));
	delist(this);
	if (!kLooperFlaws.gone_late) {
		core->looper.store(nullptr, std::memory_order_release);
	}
	core->queue.close();
	revoke_grants(*core, 0, 0, 0, true);
	for (auto& s : core->new_sources) {
		s->close();
	}
	core->new_sources.clear();
	d.sources.close_all();
	delete std::exchange(d.current, nullptr);
	core->queue.clear();
	BLooper::SetCommonFilterList(nullptr);
	for (BHandler* const h : d.handlers) {
		HandlerAccess::data(*h).next = nullptr;
		HandlerAccess::set_looper(*h, nullptr);
	}
	if (kDebug) {
		order_gone(*core);
	}
	delete fLooper;
	(void)core->unlock_fully(); // each that waits for the lock sees that the looper is gone
	if (kLooperFlaws.gone_late) {
		snooze(1000); // long enough to be seen
		core->looper.store(nullptr, std::memory_order_release);
	}
}
BArchivable* BLooper::Instantiate(BMessage* archive)
{
	return validate_instantiation(archive, "BLooper") ? new BLooper(archive) : nullptr;
}
status_t BLooper::Archive(BMessage* into, bool deep) const
{
	status_t status = BHandler::Archive(into, deep);
	if (status == B_OK) {
		status = into->AddInt32("_port_cap", int32(fLooper->core->queue.capacity));
	}
	return status == B_OK ? into->AddInt32("_prio", fLooper->priority) : status;
}
status_t BLooper::Perform(perform_code code, void* argument)
{
	return BHandler::Perform(code, argument);
}

status_t BLooper::PostMessage(uint32 command)
{
	BMessage message(command);
	return PostMessage(&message);
}
status_t BLooper::PostMessage(BMessage* message)
{
	return PostMessage(message, this);
}
status_t BLooper::PostMessage(uint32 command, BHandler* handler, BHandler* reply_to)
{
	BMessage message(command);
	return PostMessage(&message, handler, reply_to);
}
status_t BLooper::PostMessage(BMessage* message, BHandler* handler, BHandler* reply_to)
{
	status_t status = B_OK;
	const BMessenger to(handler, this, &status);
	return status == B_OK ? to.SendMessage(message, reply_to, 0) : status;
}

namespace {

// The sender is told first: Quit() does not come back.
void quit_requested(BLooper& looper, BMessage& message)
{
	const bool yes = looper.QuitRequested();
	if (message.IsSourceWaiting()) {
		BMessage reply(B_REPLY);
		(void)reply.AddBool("result", yes);
		(void)reply.AddInt64("thread", looper.Thread());
		(void)message.SendReply(&reply);
	}
	if (yes) {
		looper.Quit();
	}
}

} // namespace

void BLooper::DispatchMessage(BMessage* message, BHandler* handler)
{
	if (message->what == B_QUIT_REQUESTED && handler == this) {
		quit_requested(*this, *message);
	} else {
		handler->MessageReceived(message);
	}
}
BMessage* BLooper::CurrentMessage() const
{
	return fLooper->current;
}
BMessage* BLooper::DetachCurrentMessage()
{
	must_be_locked(this, "DetachCurrentMessage()");
	BMessage* const message = std::exchange(fLooper->current, nullptr);
	const Delivered* const d = message == nullptr ? nullptr : delivery_of(*message);
	if (d != nullptr && d->debt != nullptr) {
		d->debt->let_out(); // any thread may answer it now
	}
	return message;
}
BMessageQueue* BLooper::MessageQueue() const
{
	return &fLooper->queue;
}
bool BLooper::IsMessageWaiting() const
{
	return !fLooper->queue.IsEmpty() || fLooper->sources.active();
}
BMessage* BLooper::MessageFromPort(bigtime_t timeout)
{
	return LooperAccess::next(*this, timeout);
}

void BLooper::AddHandler(BHandler* handler)
{
	must_be_locked(this, "AddHandler()");
	if (handler != nullptr && handler->Looper() == nullptr) {
		fLooper->handlers.push_back(handler);
		HandlerAccess::set_looper(*handler, this);
		if (handler != this) {
			handler->SetNextHandler(this);
		}
	}
}
bool BLooper::RemoveHandler(BHandler* handler)
{
	must_be_locked(this, "RemoveHandler()");
	if (handler == nullptr || handler->Looper() != this ||
	    std::erase(fLooper->handlers, handler) == 0) {
		return false;
	}
	if (fLooper->preferred == handler) {
		fLooper->preferred = nullptr;
	}
	HandlerAccess::data(*handler).next = nullptr;
	HandlerAccess::set_looper(*handler, nullptr);
	return true;
}
int32 BLooper::CountHandlers() const
{
	must_be_locked(this, "CountHandlers()");
	return int32(fLooper->handlers.size());
}
BHandler* BLooper::HandlerAt(int32 index) const
{
	must_be_locked(this, "HandlerAt()");
	return index < 0 || index >= CountHandlers() ? nullptr : fLooper->handlers[size_t(index)];
}
int32 BLooper::IndexOf(BHandler* handler) const
{
	must_be_locked(this, "IndexOf()");
	const auto found = std::ranges::find(fLooper->handlers, handler);
	return found == fLooper->handlers.end() ? -1 : int32(found - fLooper->handlers.begin());
}
BHandler* BLooper::PreferredHandler() const
{
	return fLooper->preferred;
}
void BLooper::SetPreferredHandler(BHandler* handler)
{
	fLooper->preferred = handler != nullptr && handler->Looper() == this && IndexOf(handler) >= 0
	                         ? handler
	                         : nullptr;
}

thread_id BLooper::Run()
{
	must_be_locked(this, "Run()");
	LooperData& d = *fLooper;
	if (d.run_called) {
		stop("a looper runs once");
		return B_ERROR;
	}
	if (d.core->signal == 0) {
		return B_NO_MEMORY;
	}
	const char* const name = Name();
	const thread_id thread =
	    spawn_thread(LooperAccess::thread, name == nullptr ? "looper" : name, d.priority, this);
	if (thread < 0) {
		return thread;
	}
	d.run_called = true;
	__atomic_store_n(&d.core->wait.thread, uint64(thread), __ATOMIC_RELEASE);
	const Ref<LooperCore> core = d.core; // it may be gone when this returns
	(void)core->unlock_fully();
	(void)resume_thread(thread);
	return thread;
}
void BLooper::Loop()
{
	must_be_locked(this, "Loop()");
	LooperData& d = *fLooper;
	if (d.run_called) {
		stop("a looper runs once");
		return;
	}
	d.run_called = true;
	const Ref<LooperCore> core = d.core;
	__atomic_store_n(&core->wait.thread, uint64(find_thread(nullptr)), __ATOMIC_RELEASE);
	(void)core->unlock_fully();
	LooperAccess::loop(*this);
	(void)core->unlock_fully();
	LooperAccess::ended(*core);
}
void BLooper::Quit()
{
	must_be_locked(this, "Quit()");
	LooperData& d = *fLooper;
	Ref<LooperCore> core = d.core;
	if (!d.run_called) {
		delete this;
	} else if (Thread() == find_thread(nullptr)) {
		d.terminating = true;
		delete this;
		LooperAccess::ended(*core);
		core->let_go(); // the thread's
		core = {};      // nothing on this stack is destroyed any more
		exit_thread(B_OK);
	} else {
		(void)PostMessage(_QUIT_);
		(void)core->unlock_fully();
		wait_for_end(*core);
	}
}
bool BLooper::QuitRequested()
{
	return true;
}

status_t BLooper::LockWithTimeout(bigtime_t timeout)
{
	const Ref<LooperCore> core = core_of(this); // the object may be gone
	return core ? core->lock(timeout, __builtin_return_address(0)) : B_BAD_VALUE;
}
bool BLooper::Lock()
{
	const Ref<LooperCore> core = core_of(this);
	return core && core->lock(B_INFINITE_TIMEOUT, __builtin_return_address(0)) == B_OK;
}
void BLooper::Unlock()
{
	fLooper->core->unlock();
}
bool BLooper::IsLocked() const
{
	const Ref<LooperCore> core = core_of(this);
	return core && core->locked_by_me();
}
thread_id BLooper::LockingThread() const
{
	return thread_id(__atomic_load_n(&fLooper->core->wait.owner, __ATOMIC_ACQUIRE));
}
int32 BLooper::CountLocks() const
{
	return LockingThread() == 0 ? 0 : fLooper->core->nesting;
}
int32 BLooper::CountLockRequests() const
{
	return atomic_get(&fLooper->core->requests);
}
thread_id BLooper::Thread() const
{
	return thread_id(__atomic_load_n(&fLooper->core->wait.thread, __ATOMIC_ACQUIRE));
}
team_id BLooper::Team() const
{
	return own_team();
}
BLooper* BLooper::LooperForThread(thread_id thread)
{
	return thread == 0 ? nullptr : looper_of(thread);
}

void BLooper::AddCommonFilter(BMessageFilter* filter)
{
	must_be_locked(this, "AddCommonFilter()");
	if (fLooper->common_filters == nullptr) {
		fLooper->common_filters = new BList;
	}
	if (fLooper->common_filters->AddItem(filter)) {
		HandlerAccess::set_looper(*filter, this);
	}
}
bool BLooper::RemoveCommonFilter(BMessageFilter* filter)
{
	must_be_locked(this, "RemoveCommonFilter()");
	if (fLooper->common_filters == nullptr || !fLooper->common_filters->RemoveItem(filter)) {
		return false;
	}
	HandlerAccess::set_looper(*filter, nullptr);
	return true;
}
void BLooper::SetCommonFilterList(BList* filters)
{
	if (filters == fLooper->common_filters) {
		return;
	}
	delete_filters(fLooper->common_filters);
	fLooper->common_filters = filters;
	for (int32 i = 0; filters != nullptr && i < filters->CountItems(); i++) {
		HandlerAccess::set_looper(*static_cast<BMessageFilter*>(filters->ItemAt(i)), this);
	}
}
BList* BLooper::CommonFilterList() const
{
	return fLooper->common_filters;
}

// ---- BMessageQueue ------------------------------------------------------------------------------

BMessageQueue::BMessageQueue() : fQueue(new Queue)
{
	fQueue->of_program = true;
}
BMessageQueue::BMessageQueue(Queue* looper_s) : fQueue(looper_s)
{
}
BMessageQueue::~BMessageQueue()
{
	if (fQueue->of_program) {
		delete fQueue;
	}
}
void BMessageQueue::AddMessage(BMessage* message)
{
	if (message != nullptr && fQueue->append(message) != B_OK) {
		delete message;
	}
}
void BMessageQueue::RemoveMessage(BMessage* message)
{
	(void)fQueue->remove(message);
}
BMessage* BMessageQueue::NextMessage()
{
	const std::scoped_lock hold(fQueue->lock);
	BMessage* const first = fQueue->at(0);
	return first != nullptr && fQueue->remove(first) ? first : nullptr;
}
bool BMessageQueue::IsNextMessage(const BMessage* message) const
{
	return message != nullptr && fQueue->at(0) == message;
}
int32 BMessageQueue::CountMessages() const
{
	const std::scoped_lock hold(fQueue->lock);
	return int32(fQueue->count);
}
bool BMessageQueue::IsEmpty() const
{
	return CountMessages() == 0;
}
BMessage* BMessageQueue::FindMessage(int32 index) const
{
	return fQueue->at(index);
}
BMessage* BMessageQueue::FindMessage(uint32 what, int32 index) const
{
	return fQueue->find(what, index);
}
bool BMessageQueue::Lock()
{
	return fQueue->lock.Lock();
}
void BMessageQueue::Unlock()
{
	fQueue->lock.Unlock();
}
bool BMessageQueue::IsLocked() const
{
	return fQueue->lock.IsLocked();
}
