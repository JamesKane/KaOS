// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "link.hpp"

#include "../../../servers/registrar/requests.hpp"
#include "../message/caps.hpp"
#include "../private/kaos/messenger.h"
#include "../transport/team.hpp"

#include <AppDefs.h>
#include <Autolock.h>
#include <Handler.h>
#include <algorithm>
#include <cstring>
#include <kaos/lookup/lookup.hpp>
#include <memory>

namespace BPrivate {

namespace {

using namespace kaos::registrar;

constexpr bigtime_t kPatience = 10'000'000;          // LLD-03.4 §4.10
constexpr bigtime_t kFarewell = 1'000'000;           // nobody waits longer to be let go
constexpr uint64 kLeash = uint64{0x4c45'4153} << 32; // the cookies that are ours, with the age

bigtime_t left(bigtime_t until)
{
	return until == B_INFINITE_TIMEOUT ? until : std::max<bigtime_t>(until - system_time(), 1);
}

status_t copy_of(kaos_handle_t handle, Handle& copy)
{
	kaos_handle_t made = 0;
	const status_t status = copy_handle(handle, made);
	copy = Handle(status == B_OK ? made : 0);
	return status;
}

int32 look_again(void* cookie)
{
	const std::unique_ptr<uint64> its(static_cast<uint64*>(cookie));
	registrar_link().again(*its & 0xffff'ffff);
	return 0;
}

} // namespace

Link& registrar_link()
{
	static auto* const link = new Link; // for good: threads may use it to the end
	return *link;
}
AppLink* app_link()
{
	return &registrar_link();
}

Link::Sent Link::send(const BMessenger& to, const BMessage& request, BMessage& reply,
                      bigtime_t until, status_t& status)
{
	BMessage copy(request);
	const bigtime_t delivery = until == B_INFINITE_TIMEOUT ? kPatience : left(until);
	status = to.SendMessage(&copy, &reply, delivery, left(until));
	if (status == B_BAD_PORT_ID) {
		return Sent::dead;
	}
	if (status != B_OK) {
		return Sent::failed;
	}
	if (reply.what == B_NO_REPLY) { // it answers whatever it gets
		return Sent::dead_with_it;
	}
	status = reply.GetInt32("error", B_ERROR);
	return Sent::answered;
}

bool Link::current(BMessenger& to, uint64& age)
{
	const BAutolock hold(lock_);
	to = to_;
	age = age_;
	return to.IsValid();
}

uint64 Link::age()
{
	const BAutolock hold(lock_);
	return age_;
}

// Another way than the one of that age, unless somebody has made it already.
status_t Link::renew(uint64 broken, bigtime_t until)
{
	const BAutolock one(renewing_);
	BMessenger to;
	uint64 age = 0;
	if ((void)current(to, age); age != broken) {
		return B_OK;
	}
	const LaunchFacts& f = launch_facts();
	Handle badge;
	if (age != 0 || f.registrar == 0 ||
	    copy_of(f.registrar, badge) != B_OK) { // slot 1 is the first one's
		if (f.lookup == 0) {
			return B_NO_INIT;
		}
		kaos_handle_t found = 0;
		const uint32 tag = kaos::registrar::messenger(launch_caller(), f.lookup,
		                                              uint32(left(until) / 1000 + 1), found);
		if (tag != KAOS_LOOKUP_DONE) {
			return tag == KAOS_LOOKUP_TIMED_OUT || tag == KAOS_LOOKUP_NOT_READY ? B_TIMED_OUT
			       : tag == KAOS_LOOKUP_NO_MEMORY || tag == KAOS_LOOKUP_LIMIT   ? B_NO_MEMORY
			                                                                    : B_NO_INIT;
		}
		badge = Handle(found);
	}
	to = messenger_over(badge.leave());
	age++;
	std::vector<BMessage> watchers;
	{
		const BAutolock hold(lock_);
		watchers = watchers_;
	}
	// If it dies over this, whoever uses it next sees that.
	BMessage reply;
	status_t status = B_OK;
	if (application_ != nullptr && enroll(to, age, until, reply, status) == Sent::answered &&
	    status != B_OK) {
		report("the registrar that started again does not know this program");
	}
	for (const BMessage& w : watchers) {
		(void)send(to, w, reply, until, status);
	}
	const BAutolock hold(lock_);
	to_ = std::move(to);
	age_ = age;
	return B_OK;
}

status_t Link::ask(const BMessage& request, BMessage& reply, Mode mode)
{
	const bigtime_t until = system_time() + kPatience;
	for (;;) {
		BMessenger to;
		uint64 age = 0;
		if (current(to, age)) {
			status_t status = B_OK;
			const Sent sent =
			    send(to, request, reply, mode == Mode::once ? B_INFINITE_TIMEOUT : until, status);
			if (sent == Sent::answered || sent == Sent::failed) {
				return status;
			}
			if (sent == Sent::dead_with_it && mode == Mode::once) {
				return B_ERROR;
			}
			if (system_time() >= until) {
				return B_TIMED_OUT;
			}
		}
		if (const status_t status = renew(age, until); status != B_OK) {
			return status;
		}
	}
}
status_t Link::ask(const BMessage& request)
{
	BMessage reply;
	return ask(request, reply);
}

void Link::forget_watcher(const BMessage& like, uint32 start)
{
	BMessenger target;
	(void)like.FindMessenger("target", &target);
	const BAutolock hold(lock_);
	std::erase_if(watchers_, [&](const BMessage& w) {
		BMessenger its;
		return w.what == start && w.FindMessenger("target", &its) == B_OK && its == target &&
		       std::strcmp(w.GetString("name", ""), like.GetString("name", "")) == 0;
	});
}
status_t Link::watch(const BMessage& start)
{
	forget_watcher(start, start.what);
	{
		const BAutolock hold(lock_);
		watchers_.push_back(start);
	}
	const status_t status = ask(start);
	if (status != B_OK) {
		forget_watcher(start, start.what);
	}
	return status;
}
status_t Link::unwatch(const BMessage& stop, uint32 start)
{
	forget_watcher(stop, start);
	return ask(stop);
}

// ---- The application ----------------------------------------------------------------------------

bool Link::arguments(BMessage& message)
{
	const std::vector<const char*>& argv = launch_facts().argv;
	message = BMessage(B_ARGV_RECEIVED);
	(void)message.AddInt32("argc", int32(argv.size()));
	for (const char* const a : argv) {
		(void)message.AddString("argv", a);
	}
	(void)message.AddString("cwd", launch_directory().c_str());
	return argv.size() > 1;
}

Link::Sent Link::enroll(const BMessenger& to, uint64 age, bigtime_t until, BMessage& reply,
                        status_t& status)
{
	// It says which team this is, by the kernel's word. The first thread's could not be sent.
	Handle proof;
	status = copy_with(dispatcher_thread(), uint32{KAOS_RIGHT_INSPECT} | KAOS_RIGHT_GRANT, proof);
	if (status != B_OK) {
		return Sent::failed;
	}
	BMessage m(kRegister);
	(void)m.AddString("signature", signature_.c_str());
	(void)m.AddUInt32("flags", launch_facts().flags);
	// By policy the registrar gives this one to others, who script the program with it.
	(void)m.AddMessenger("messenger", BMessenger(application_).ForScripting());
	// And this one to nobody: its end is the registrar's.
	(void)m.AddMessenger("leash", messenger_for(application_, kLeash | age, true));
	if (m.AddHandle("thread", proof.get()) != B_OK) {
		status = B_NO_MEMORY;
		return Sent::failed;
	}
	return send(to, m, reply, until, status);
}

status_t Link::enroll(const char* signature, BHandler* application)
{
	const bigtime_t until = system_time() + kPatience;
	BMessage reply;
	for (;;) {
		BMessenger to;
		uint64 age = 0;
		if (current(to, age)) {
			const BAutolock one(renewing_);
			signature_ = signature;
			application_ = application;
			status_t status = B_OK;
			const Sent sent = enroll(to, age, until, reply, status);
			if (sent == Sent::answered && status == B_OK) {
				return B_OK;
			}
			application_ = nullptr;
			if (sent == Sent::answered || sent == Sent::failed) {
				if (status == B_ALREADY_RUNNING) {
					hand_over(reply.GetInt64("other", -1));
				}
				return status;
			}
			if (system_time() >= until) {
				return B_TIMED_OUT;
			}
		}
		if (const status_t status = renew(age, until); status != B_OK) {
			return status == B_NO_INIT ? B_OK : status; // tests and the safe mode have none
		}
	}
}

// The program that runs already gets what this one was started with.
void Link::hand_over(team_id other)
{
	BMessage argv, get(kGetMessenger), reply;
	BMessenger to;
	(void)get.AddInt64("team", other);
	if (arguments(argv) && ask(get, reply) == B_OK &&
	    reply.FindMessenger("messenger", &to) == B_OK) {
		(void)to.SendMessage(&argv, BMessenger(), kPatience);
	}
}

void Link::withdraw()
{
	if (renewing_.LockWithTimeout(kFarewell) != B_OK) {
		return; // there is no registrar now, and the next one sees that the team has ended
	}
	const bool there = std::exchange(application_, nullptr) != nullptr;
	renewing_.Unlock();
	BMessenger to;
	uint64 age = 0;
	if (there && current(to, age)) {
		BMessage reply;
		status_t status = B_OK;
		(void)send(to, BMessage(kUnregister), reply, system_time() + kFarewell, status);
	}
}

// On the application's looper, which goes on while another thread waits for the new registrar.
void Link::lost(const BMessage& notice)
{
	const auto cookie = uint64(notice.GetInt64("cookie", 0));
	if (message_origin(notice).origin != Origin::system || cookie >> 32 != kLeash >> 32) {
		return;
	}
	auto its = std::make_unique<uint64>(cookie);
	const thread_id t = spawn_thread(look_again, "registrar again", B_NORMAL_PRIORITY, its.get());
	if (t >= 0 && resume_thread(t) == B_OK) {
		[[maybe_unused]] const uint64* const the_threads = its.release();
	}
}
void Link::again(uint64 age)
{
	{
		const BAutolock one(renewing_);
		if (application_ == nullptr) {
			return; // it was let go
		}
	}
	for (const bigtime_t until = system_time() + 6 * kPatience; system_time() < until;) {
		if (const status_t s = renew(age, system_time() + kPatience); s == B_OK || s == B_NO_INIT) {
			return;
		}
	}
}

} // namespace BPrivate
