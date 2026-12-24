// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BMessageRunner (LLD-04.3 §4.9): one thread for the team sends every runner's messages. It sleeps
// in a signal until the first is due; one that is due earlier raises it.
#include "core.hpp"

#include <MessageRunner.h>
#include <algorithm>
#include <new>

namespace BPrivate {

constexpr bigtime_t kMinInterval = 1000;

struct Runner final : Counted {
	~Runner() override;

	BMessage message;
	Ref<Target> target;
	Ref<Target> back;
	Ref<RunnerTag> tag;
	// Under the runners' lock:
	bigtime_t interval = 0;
	bigtime_t when = 0;
	int32 left = 0; // negative: for ever
	bool listed = false;
	// Of the start; one that did not start has none left.
	status_t status = B_OK;
};
Runner::~Runner() = default;

namespace {

struct Runners {
	benaphore lock = BENAPHORE_INITIALIZER;
	std::vector<Ref<Runner>> heap; // the first is due first
	kaos_handle_t signal = 0;
	thread_id thread = 0;
};
Runners& runners()
{
	static auto* const all = new Runners;
	return *all;
}

bool later(const Ref<Runner>& a, const Ref<Runner>& b)
{
	return a->when > b->when;
}
void push(Runners& all, Ref<Runner> r)
{
	r->listed = true;
	all.heap.push_back(std::move(r));
	std::ranges::push_heap(all.heap, later);
}
void remove(Runners& all, Runner& r)
{
	r.listed = false;
	std::erase_if(all.heap, [&](const Ref<Runner>& x) { return x.get() == &r; });
	std::ranges::make_heap(all.heap, later);
}

// Sends one if the last one is not still in a queue. False: there will never be another.
bool send_one(Runner& r, bool& sent)
{
	sent = false;
	if (r.tag->queued.load(std::memory_order_relaxed)) {
		return true;
	}
	SendOptions options;
	options.back = r.back;
	options.timeout = 0;
	options.tag = r.tag;
	status_t status = B_NO_MEMORY;
	try {
		status = r.target->send(r.message, std::move(options));
	} catch (const std::bad_alloc&) {
		return true; // another time
	}
	sent = status == B_OK;
	return status != B_BAD_PORT_ID;
}

status_t run_runners(void*)
{
	Runners& all = runners();
	benaphore_lock(&all.lock);
	for (;;) {
		const bigtime_t now = system_time();
		if (all.heap.empty() || all.heap.front()->when > now) {
			const Deadline until =
			    all.heap.empty() ? kForEver : deadline_in(all.heap.front()->when - now);
			benaphore_unlock(&all.lock);
			(void)signal_wait(all.signal, until);
			benaphore_lock(&all.lock);
			continue;
		}
		std::ranges::pop_heap(all.heap, later);
		const Ref<Runner> r = std::move(all.heap.back());
		all.heap.pop_back();
		r->listed = false;
		benaphore_unlock(&all.lock);
		bool sent = false;
		const bool more = send_one(*r, sent);
		benaphore_lock(&all.lock);
		if (sent && r->left > 0) {
			r->left--;
		}
		if (!more) {
			r->left = 0;
		}
		// Somebody may have stopped it, or put it back with another interval, meanwhile.
		if (r->left != 0 && !r->listed) {
			// After a stall the beat goes on; what was missed is not made up for.
			const bigtime_t missed = std::max<bigtime_t>(0, system_time() - r->when) / r->interval;
			r->when += (missed + 1) * r->interval;
			push(all, r);
		}
	}
}

status_t start(Runners& all) // under the lock
{
	if (all.signal == 0) {
		all.signal = signal_create();
	}
	if (all.signal == 0) {
		return B_NO_MEMORY;
	}
	if (all.thread <= 0) {
		all.thread = spawn_thread(run_runners, "_msg_runner_", B_URGENT_DISPLAY_PRIORITY, nullptr);
		if (all.thread < 0) {
			return status_t(all.thread);
		}
		(void)resume_thread(all.thread);
	}
	return B_OK;
}

status_t start_runner(const BMessenger& target, const BMessage* message, bigtime_t interval,
                      int32 count, const BMessenger& reply_to, Ref<Runner>& runner)
{
	try {
		runner = Ref<Runner>::adopt(new Runner);
		runner->status = B_BAD_VALUE;
		if (message == nullptr || count == 0 || !target.IsValid()) {
			return B_BAD_VALUE;
		}
		runner->status = B_NO_MEMORY; // until it runs
		runner->message = *message;
		runner->target = MessengerAccess::target(target);
		runner->back = MessengerAccess::target(reply_to);
		runner->tag = Ref<RunnerTag>::adopt(new RunnerTag);
		runner->interval = std::max(interval, kMinInterval);
		runner->when = system_time() + runner->interval;
		Runners& all = runners();
		const BenaphoreGuard hold(all.lock);
		const status_t status = start(all);
		runner->status = status;
		if (status == B_OK) {
			runner->left = count;
			push(all, runner);
			signal_raise(all.signal, 1);
		}
		return status;
	} catch (const std::bad_alloc&) {
		return B_NO_MEMORY;
	}
}

} // namespace

} // namespace BPrivate

using namespace BPrivate;

void BMessageRunner::Start(const BMessenger& target, const BMessage* message, bigtime_t interval,
                           int32 count, const BMessenger& reply_to)
{
	Ref<Runner> runner;
	(void)start_runner(target, message, interval, count, reply_to, runner); // the runner knows
	fRunner = runner.get() != nullptr ? runner.leave() : nullptr;
}
BMessageRunner::BMessageRunner(const BMessenger& target, const BMessage* message,
                               bigtime_t interval, int32 count)
{
	Start(target, message, interval, count, be_app_messenger);
}
BMessageRunner::BMessageRunner(const BMessenger& target, const BMessage& message,
                               bigtime_t interval, int32 count)
{
	Start(target, &message, interval, count, be_app_messenger);
}
BMessageRunner::BMessageRunner(const BMessenger& target, const BMessage* message,
                               bigtime_t interval, int32 count, const BMessenger& reply_to)
{
	Start(target, message, interval, count, reply_to);
}
BMessageRunner::BMessageRunner(const BMessenger& target, const BMessage& message,
                               bigtime_t interval, int32 count, const BMessenger& reply_to)
{
	Start(target, &message, interval, count, reply_to);
}
BMessageRunner::~BMessageRunner()
{
	if (fRunner != nullptr) {
		(void)SetCount(0);
		fRunner->let_go();
	}
}
status_t BMessageRunner::InitCheck() const
{
	return fRunner == nullptr ? B_NO_MEMORY : fRunner->status;
}

status_t BMessageRunner::SetInterval(bigtime_t interval)
{
	if (InitCheck() != B_OK) {
		return B_NO_INIT;
	}
	Runners& all = runners();
	const BenaphoreGuard hold(all.lock);
	if (fRunner->left == 0) {
		return B_BAD_VALUE;
	}
	remove(all, *fRunner);
	fRunner->interval = std::max(interval, kMinInterval);
	fRunner->when = system_time() + fRunner->interval;
	push(all, Ref<Runner>::share(fRunner));
	signal_raise(all.signal, 1);
	return B_OK;
}
status_t BMessageRunner::SetCount(int32 count)
{
	if (InitCheck() != B_OK) {
		return B_NO_INIT;
	}
	Runners& all = runners();
	const BenaphoreGuard hold(all.lock);
	if (fRunner->left == 0) {
		return B_BAD_VALUE;
	}
	fRunner->left = count;
	if (count == 0) {
		remove(all, *fRunner);
	}
	return B_OK;
}
status_t BMessageRunner::GetInfo(bigtime_t* interval, int32* count) const
{
	if (InitCheck() != B_OK) {
		return B_NO_INIT;
	}
	const BenaphoreGuard hold(runners().lock);
	if (fRunner->left == 0) {
		return B_BAD_VALUE;
	}
	if (interval != nullptr) {
		*interval = fRunner->interval;
	}
	if (count != nullptr) {
		*count = fRunner->left;
	}
	return B_OK;
}

status_t BMessageRunner::StartSending(const BMessenger& target, const BMessage* message,
                                      bigtime_t interval, int32 count)
{
	return StartSending(target, message, interval, count, be_app_messenger);
}
status_t BMessageRunner::StartSending(const BMessenger& target, const BMessage* message,
                                      bigtime_t interval, int32 count, const BMessenger& reply_to)
{
	Ref<Runner> runner;
	return start_runner(target, message, interval, count, reply_to, runner);
}
