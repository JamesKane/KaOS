// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Threads of the Kernel Kit over the host's, and what looper/system.hpp asks for: signals and waits
// on the host's futex.
#include "../../../system/kits/app/looper/core.hpp"
#include "../sync/host_sys.hpp"

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <pthread.h>

using Sys = kaos::hosttest::HostSys<>;

namespace {

struct Thread {
	thread_func function;
	void* data;
	bool ended = false;
	status_t status = B_OK;
};
// Never destroyed: threads that nobody waits for may end after main().
// NOLINTBEGIN(bugprone-throwing-static-initialization)
auto& g_lock = *new std::mutex;
auto& g_ended = *new std::condition_variable;
auto& g_threads = *new std::map<thread_id, std::shared_ptr<Thread>>;
// NOLINTEND(bugprone-throwing-static-initialization)
thread_id g_next = thread_id{1} << 32;
thread_local thread_id t_me;

void* run(void* argument)
{
	t_me = reinterpret_cast<thread_id>(argument);
	std::shared_ptr<Thread> t;
	{
		const std::lock_guard hold(g_lock);
		t = g_threads.at(t_me);
	}
	exit_thread(t->function(t->data));
}

} // namespace

thread_id find_thread(const char*) // of the caller alone
{
	if (t_me == 0) {
		t_me = gettid();
	}
	return t_me;
}
thread_id spawn_thread(thread_func function, const char*, int32, void* data)
{
	const std::lock_guard hold(g_lock);
	const thread_id id = g_next++;
	g_threads[id] = std::make_shared<Thread>(Thread{.function = function, .data = data});
	return id;
}
status_t resume_thread(thread_id id)
{
	pthread_t thread{};
	if (pthread_create(&thread, nullptr, run, reinterpret_cast<void*>(id)) != 0) {
		return B_NO_MORE_THREADS;
	}
	(void)pthread_detach(thread);
	return B_OK;
}
void exit_thread(status_t status)
{
	{
		const std::lock_guard hold(g_lock);
		const auto& t = g_threads.at(t_me);
		t->status = status;
		t->ended = true;
	}
	g_ended.notify_all();
	pthread_exit(nullptr);
}
status_t wait_for_thread(thread_id id, status_t* status)
{
	std::unique_lock hold(g_lock);
	const auto found = g_threads.find(id);
	if (found == g_threads.end()) {
		return B_BAD_THREAD_ID;
	}
	const auto t = found->second;
	g_ended.wait(hold, [&] { return t->ended; });
	*status = t->status;
	g_threads.erase(id);
	return B_OK;
}
status_t rename_thread(thread_id, const char*)
{
	return B_OK;
}

namespace BPrivate {

Deadline deadline_in(bigtime_t timeout)
{
	if (timeout == B_INFINITE_TIMEOUT) {
		return kForEver;
	}
	return timeout <= 0 ? kNotAtAll : kaos::hosttest::now_ns() + uint64(timeout) * 1000;
}
bool word_wait(const uint32* word, uint32 expected, Deadline deadline)
{
	return Sys::wait(word, expected, deadline);
}
void word_wake_all(const uint32* word)
{
	Sys::wake(word, INT32_MAX);
}

team_id own_team()
{
	return getpid();
}

namespace {

struct Signal { // a handle is its address
	std::mutex lock;
	std::condition_variable raised;
	uint64 bits = 0;
};
std::atomic<int> g_signals;

} // namespace

int host_open_signals()
{
	return g_signals.load();
}
kaos_handle_t signal_create()
{
	g_signals++;
	return reinterpret_cast<kaos_handle_t>(new Signal);
}
void signal_raise(kaos_handle_t signal, uint64 bits)
{
	auto& s = *reinterpret_cast<Signal*>(signal);
	const std::lock_guard hold(s.lock);
	s.bits |= bits;
	s.raised.notify_all();
}
uint64 signal_wait(kaos_handle_t signal, Deadline deadline)
{
	auto& s = *reinterpret_cast<Signal*>(signal);
	std::unique_lock hold(s.lock);
	const auto there = [&] { return s.bits != 0; };
	if (deadline == kForEver) {
		s.raised.wait(hold, there);
	} else {
		(void)s.raised.wait_until(
		    hold, std::chrono::steady_clock::time_point(std::chrono::nanoseconds(deadline)), there);
	}
	return std::exchange(s.bits, 0);
}
[[gnu::weak]] status_t copy_handle(kaos_handle_t, kaos_handle_t&) // a test may have its own
{
	return B_NOT_SUPPORTED;
}
void close_handle(kaos_handle_t signal)
{
	g_signals--;
	delete reinterpret_cast<Signal*>(signal);
}

// There is no other team.
status_t grant_badge(LooperCore&, uint32, uint64, uint32, kaos_handle_t&)
{
	return B_NOT_SUPPORTED;
}
void revoke_grants(LooperCore&, uint32, uint64, uint32, bool)
{
}
Ref<Target>
target_over(Ref<Cap> cap) // NOLINT(performance-unnecessary-value-param): as libbe has it
{
	return Ref<Target>::share(dynamic_cast<Target*>(cap.get()));
}

constinit void (*g_report)(const char*) = nullptr;
constinit void (*g_stop)(const char*) = nullptr;
void report(const char* text)
{
	if (g_report != nullptr) {
		g_report(text);
	} else {
		std::printf("libbe: %s\n", text);
	}
}
void stop(const char* text)
{
	if (g_stop != nullptr) {
		g_stop(text);
		return;
	}
	report(text);
	std::abort();
}

} // namespace BPrivate
