// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// As much of the Kernel Kit as libbe uses, over the kernel's calls alone, for programs of tier H3
// (LLD-12.2): there libbe's own sources run in several teams on the real kernel core.
#include "kernel_kit.hpp"

#include "../../../system/kits/app/transport/kernel.hpp"
#include "../../../system/runtime/libroot/os/sync/benaphore.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <kaos/abi/calls.h>
#include <kaos/abi/start.h>
#include <kaos/abi/support.h>
#include <kaos/abi/syscall.h>
#include <map>
#include <string>

namespace {

const kaos_start_info* g_start;
const kaos_support_page* g_support;

kaos_sysret sys(uint64 number, uint64 a0 = 0, uint64 a1 = 0, uint64 a2 = 0, uint64 a3 = 0,
                uint64 a4 = 0, uint64 a5 = 0)
{
	return kaos_syscall(number, a0, a1, a2, a3, a4, a5);
}
uint64 address(const void* p)
{
	return reinterpret_cast<uint64>(p);
}

struct Sys {
	static constexpr kaos::root::sync::Flaws kFlaws{};
	using Order = kaos::sync::Order;
	static uint32_t load32(const uint32_t* p, Order)
	{
		return __atomic_load_n(p, __ATOMIC_ACQUIRE);
	}
	static uint32_t exchange32(uint32_t* p, uint32_t v, Order)
	{
		return __atomic_exchange_n(p, v, __ATOMIC_ACQ_REL);
	}
	static bool cas32(uint32_t* p, uint32_t expect, uint32_t want, Order)
	{
		return __atomic_compare_exchange_n(p, &expect, want, false, __ATOMIC_ACQ_REL,
		                                   __ATOMIC_ACQUIRE);
	}
	static bool wait(const uint32_t* p, uint32_t expect, uint64_t deadline)
	{
		return sys(KAOS_SYS_ADDR_WAIT, address(p), expect, deadline).status != KAOS_TIMED_OUT;
	}
	static void wake(const uint32_t* p, uint32_t n)
	{
		(void)sys(KAOS_SYS_ADDR_WAKE, address(p), n);
	}
};
using Lock = kaos::root::sync::Benaphore<Sys>;

struct Thread {
	thread_func function = nullptr;
	void* data = nullptr;
	int32 priority = 0;
	std::string name;
	uint64* words = nullptr;
	uint32 ended = 0;
	uint32 over = 0; // the kernel's
	status_t status = B_OK;
	thread_id id = 0;
	kaos_handle_t handle = 0;
};
struct Threads {
	uint32 lock = 0;
	std::map<thread_id, Thread*> all;
	thread_id next = 1;
};
Threads& threads()
{
	static auto* const all = new Threads;
	return *all;
}
thread_local Thread* t_me;

Thread& me()
{
	if (t_me == nullptr) { // the first
		t_me = new Thread;
		t_me->words = reinterpret_cast<uint64*>(g_start->msg_page);
		Lock::lock(&threads().lock);
		t_me->id = threads().next++;
		threads().all[t_me->id] = t_me;
		Lock::unlock(&threads().lock);
	}
	return *t_me;
}
kaos_handle_t handle_of(thread_id id) // 0: there is no such thread
{
	Lock::lock(&threads().lock);
	const auto found = threads().all.find(id);
	const kaos_handle_t handle = found == threads().all.end() ? 0 : found->second->handle;
	Lock::unlock(&threads().lock);
	return handle;
}
void begin(uint64 argument)
{
	t_me = reinterpret_cast<Thread*>(argument);
	exit_thread(t_me->function(t_me->data));
}

} // namespace

#if defined(KAOS_KIT_IN_SERVICE)
// The program is a service, which `init` started: it says what the kernel would have said.
void kernel_kit_begin(uint64 msg_page, kaos_handle_t domain, const kaos_support_page* support)
{
	static kaos_start_info own{};
	own.msg_page = msg_page;
	own.domain = domain;
	g_start = &own;
	g_support = support;
}
#else
extern "C" void kaos_host_main(uint64_t start, uint64_t support)
{
	g_start = reinterpret_cast<const kaos_start_info*>(start);
	g_support = reinterpret_cast<const kaos_support_page*>(support);
	end_team(team_main(reinterpret_cast<const uint64*>(g_start + 1)));
}
#endif
void end_team(int code)
{
	(void)sys(KAOS_SYS_DOMAIN_KILL, g_start->domain, uint64(code));
	(void)sys(KAOS_SYS_THREAD_EXIT, 0);
	std::abort();
}
void write_log(const char* text)
{
	const std::string line = std::string(text) + "\n";
	(void)sys(KAOS_SYS_LOG_WRITE, address(line.data()), line.size());
}
kaos_handle_t BPrivate::own_thread()
{
	return me().handle;
}
kaos_handle_t thread_proof(thread_id thread)
{
	const kaos_handle_t handle = handle_of(thread);
	return sys(KAOS_SYS_CAP_COPY, handle, uint32{KAOS_RIGHT_INSPECT} | KAOS_RIGHT_GRANT).r1;
}
uint64 frames_charged()
{
	kaos_domain_info info{};
	(void)sys(KAOS_SYS_DOMAIN_INFO, g_start->domain, address(&info));
	return info.frames_used;
}

// ---- OS.h ---------------------------------------------------------------------------------------

nanotime_t system_time_nsecs()
{
	return nanotime_t(kaos_ticks_to_ns(g_support, kaos_rdtime()));
}
bigtime_t system_time()
{
	return system_time_nsecs() / 1000;
}
unsigned long real_time_clock() // never the host's: files have the times of this system
{
	const kaos_utc u = kaos_support_utc(g_support);
	return u.seconds + kaos_ticks_to_ns(g_support, kaos_rdtime() - u.ticks_at) / 1'000'000'000;
}
status_t snooze(bigtime_t amount)
{
	const uint32 word = 0;
	const uint64 until = uint64(system_time_nsecs()) + uint64(amount) * 1000;
	while (amount > 0 && Sys::wait(&word, 0, until)) {
	}
	return B_OK;
}
void benaphore_init(benaphore* lock)
{
	*lock = BENAPHORE_INITIALIZER;
}
void benaphore_lock(benaphore* lock)
{
	(void)Lock::lock(lock);
}
status_t benaphore_lock_etc(benaphore* lock, uint32 flags, bigtime_t timeout)
{
	const uint64 deadline =
	    (flags & B_RELATIVE_TIMEOUT) != 0 ? BPrivate::deadline_in(timeout) : BPrivate::kForEver;
	if (Lock::lock(lock, deadline)) {
		return B_OK;
	}
	return deadline == BPrivate::kNotAtAll ? B_WOULD_BLOCK : B_TIMED_OUT;
}
void benaphore_unlock(benaphore* lock)
{
	Lock::unlock(lock);
}

thread_id find_thread(const char*) // of the caller alone
{
	return me().id;
}
thread_id spawn_thread(thread_func function, const char* name, int32 priority, void* data)
{
	const kaos_handle_t page = sys(KAOS_SYS_MEM_CREATE, 1, KAOS_MEM_EAGER).r1;
	const uint64 words = sys(KAOS_SYS_VM_MAP, g_start->domain, page, 0, 1, 0,
	                         uint32{KAOS_PROT_READ} | KAOS_PROT_WRITE)
	                         .r1;
	if (words == 0) {
		write_log((std::string("no page for the thread ") + name).c_str());
		return B_NO_MEMORY;
	}
	auto* const t = new Thread;
	t->function = function;
	t->data = data;
	t->name = name;
	t->words = reinterpret_cast<uint64*>(words);
	kaos_thread_args a{};
	a.sched = sys(KAOS_SYS_SCHED_CREATE, KAOS_SCHED_TIMESHARE,
	              priority >= B_URGENT_DISPLAY_PRIORITY ? 70 : 50)
	              .r1;
	a.pc = address(reinterpret_cast<const void*>(begin));
	alignas(16) static char no_stack[16]; // the host's thread has its own
	a.sp = address(no_stack + sizeof no_stack);
	a.arg0 = address(t);
	a.exit_word = address(&t->over);
	a.msg_memory = page;
	(void)std::snprintf(a.name, sizeof a.name, "%s", name);
	const kaos_sysret made = sys(KAOS_SYS_THREAD_CREATE, g_start->domain, address(&a));
	t->handle = made.r1;
	(void)sys(KAOS_SYS_CAP_CLOSE, page);
	(void)sys(KAOS_SYS_CAP_CLOSE, a.sched);
	if (made.status != KAOS_OK) {
		write_log(("no thread " + t->name + ": " + std::to_string(int64(made.status))).c_str());
		delete t;
		return B_NO_MORE_THREADS;
	}
	Lock::lock(&threads().lock);
	const thread_id id = t->id = threads().next++;
	threads().all[id] = t;
	Lock::unlock(&threads().lock);
	return id;
}
status_t resume_thread(thread_id id)
{
	const kaos_handle_t handle = handle_of(id);
	return handle == 0                                            ? status_t{B_BAD_THREAD_ID}
	       : sys(KAOS_SYS_THREAD_START, handle).status == KAOS_OK ? B_OK
	                                                              : B_NO_MORE_THREADS;
}
void exit_thread(status_t status)
{
	Thread& t = me();
	t.status = status;
	__atomic_store_n(&t.ended, 1, __ATOMIC_RELEASE);
	Sys::wake(&t.ended, 0);
	(void)sys(KAOS_SYS_THREAD_EXIT, 0);
	std::abort();
}
status_t wait_for_thread(thread_id id, status_t* status)
{
	Lock::lock(&threads().lock);
	const auto found = threads().all.find(id);
	Thread* const t = found == threads().all.end() ? nullptr : found->second;
	Lock::unlock(&threads().lock);
	if (t == nullptr) {
		return B_BAD_THREAD_ID;
	}
	while (__atomic_load_n(&t->ended, __ATOMIC_ACQUIRE) == 0) {
		(void)Sys::wait(&t->ended, 0, 0);
	}
	*status = t->status; // the record stays: nothing says when the kernel is done with it
	return B_OK;
}
status_t rename_thread(thread_id, const char*)
{
	return B_OK;
}

// ---- looper/system.hpp, transport/kernel.hpp ----------------------------------------------------

namespace BPrivate {

Deadline deadline_in(bigtime_t timeout)
{
	if (timeout == B_INFINITE_TIMEOUT) {
		return kForEver;
	}
	return timeout <= 0 ? kNotAtAll : uint64(system_time_nsecs()) + uint64(timeout) * 1000;
}
bool word_wait(const uint32* word, uint32 expected, Deadline deadline)
{
	return Sys::wait(word, expected, deadline);
}
void word_wake_all(const uint32* word)
{
	Sys::wake(word, 0);
}
team_id own_team()
{
	static const team_id team = [] {
		kaos_cap_info info{};
		(void)facts_of(g_start->domain, info);
		return team_id(info.koid);
	}();
	return team;
}
kaos_handle_t signal_create()
{
	return sys(KAOS_SYS_SIGNAL_CREATE).r1;
}
void signal_raise(kaos_handle_t signal, uint64 bits)
{
	(void)sys(KAOS_SYS_SIGNAL_RAISE, signal, bits);
}
uint64 signal_wait(kaos_handle_t signal, Deadline deadline)
{
	const kaos_sysret r = sys(KAOS_SYS_SIGNAL_WAIT, signal, ~uint64{0}, deadline);
	return r.status == KAOS_OK ? r.r1 : 0;
}
uint64* message_words()
{
	return me().words;
}
kaos_handle_t own_domain()
{
	return g_start->domain;
}
constinit void (*g_report)(const char*) = nullptr;
constinit void (*g_stop)(const char*) = nullptr;
void report(const char* text)
{
	if (g_report != nullptr) {
		g_report(text);
	} else {
		write_log(text);
	}
}
void stop(const char* text)
{
	write_log(text);
	end_team(3);
}

} // namespace BPrivate
