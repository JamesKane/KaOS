// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The Kernel Kit's threads, their mailboxes (LLD-04.4 §4.7), and its clock.
#include "../root.hpp"
#include "../thread/thread.hpp"
#include "kit.hpp"

namespace kaos::root {

int64_t team_koid()
{
	return static_cast<int64_t>(g_team.koid);
}
kaos_handle_t own_domain()
{
	return g_team.domain;
}
status_t from_status(uint64_t kernel_status)
{
	return kaos_root_status_to_errno(kernel_status); // the same numbers
}
static_assert(EINVAL == B_BAD_VALUE && ENOMEM == B_NO_MEMORY && ETIMEDOUT == B_TIMED_OUT &&
              EAGAIN == B_WOULD_BLOCK && EDEADLK == B_WOULD_DEADLOCK && EPERM == B_NOT_ALLOWED);

namespace {

struct Mailbox {
	bool make;
	port_id port; // 0: none yet
};
// Its port, or an error. Made by the first who needs it.
port_id mailbox_of(thread_id id, bool make)
{
	Mailbox m{make, 0};
	with_thread(
	    static_cast<kaos_koid_t>(id),
	    [](Thread* t, void* context) {
		    auto* const m = static_cast<Mailbox*>(context);
		    if (t == nullptr || t->mailbox < 0) {
			    m->port = B_BAD_THREAD_ID;
			    return;
		    }
		    if (t->mailbox == 0 && m->make) {
			    const port_id made = create_hidden_port(1);
			    if (made < 0) {
				    m->port = B_NO_MEMORY;
				    return;
			    }
			    t->mailbox = made;
		    }
		    m->port = t->mailbox;
	    },
	    &m);
	return m.port;
}

} // namespace
} // namespace kaos::root

using namespace kaos::root;

extern "C" {

thread_id spawn_thread(thread_func function, const char* name, int32 priority, void* data)
{
	char cut[B_OS_NAME_LENGTH];
	copy_name(cut, name);
	return function == nullptr ? B_BAD_VALUE : spawn(function, cut, priority, data);
}
status_t resume_thread(thread_id id)
{
	return resume(static_cast<kaos_koid_t>(id));
}
status_t suspend_thread(thread_id id)
{
	return suspend(static_cast<kaos_koid_t>(id));
}
status_t kill_thread(thread_id id)
{
	return kaos::root::kill(static_cast<kaos_koid_t>(id));
}
status_t rename_thread(thread_id id, const char* name)
{
	struct Rename {
		char name[B_OS_NAME_LENGTH];
		status_t status;
	} r{};
	copy_name(r.name, name);
	with_thread(
	    static_cast<kaos_koid_t>(id),
	    [](Thread* t, void* context) {
		    auto* const r = static_cast<Rename*>(context);
		    r->status = t == nullptr ? B_BAD_THREAD_ID : pthread_setname_np(t, r->name);
	    },
	    &r);
	return r.status;
}
// A number only: each thread runs on the team's one scheduling context until libroot has one for
// each priority (D-119).
status_t set_thread_priority(thread_id id, int32 priority)
{
	int32 value = priority < B_LOWEST_ACTIVE_PRIORITY ? B_LOWEST_ACTIVE_PRIORITY
	              : priority > B_REAL_TIME_PRIORITY   ? B_REAL_TIME_PRIORITY
	                                                  : priority;
	with_thread(
	    static_cast<kaos_koid_t>(id),
	    [](Thread* t, void* context) {
		    auto* const v = static_cast<int32*>(context);
		    const int32 to = *v;
		    *v = t == nullptr ? B_BAD_THREAD_ID : t->priority;
		    if (t != nullptr) {
			    t->priority = to;
		    }
	    },
	    &value);
	return value;
}
void exit_thread(status_t status)
{
	pthread_exit(reinterpret_cast<void*>(static_cast<intptr_t>(status)));
}
status_t wait_for_thread(thread_id id, status_t* status)
{
	return wait_for(static_cast<kaos_koid_t>(id), sync::kNoLimit, status);
}
status_t wait_for_thread_etc(thread_id id, uint32 flags, bigtime_t timeout, status_t* status)
{
	return wait_for(static_cast<kaos_koid_t>(id), deadline_of(flags, timeout), status);
}
status_t on_exit_thread(void (*callback)(void*), void* data)
{
	return callback == nullptr ? B_BAD_VALUE : on_exit(callback, data) ? B_OK : B_NO_MEMORY;
}
thread_id find_thread(const char* name)
{
	if (name == nullptr) {
		return this_note().koid;
	}
	return find_named_thread(name);
}
thread_id get_pthread_thread_id(pthread_t thread)
{
	return static_cast<thread_id>(thread->koid);
}
status_t _get_thread_info(thread_id id, thread_info* info, size_t size)
{
	if (info == nullptr || size != sizeof *info) {
		return B_BAD_VALUE;
	}
	info->thread = 0;
	with_thread(
	    static_cast<kaos_koid_t>(id),
	    [](Thread* t, void* context) {
		    if (t == nullptr) {
			    return;
		    }
		    auto* const info = static_cast<thread_info*>(context);
		    kaos_thread_info k{};
		    (void)call(KAOS_SYS_THREAD_INFO, t->handle, to_word(&k));
		    *info = {.thread = static_cast<thread_id>(t->koid),
			         .team = team_koid(),
			         .name = {},
			         .state = (t->state & (kNotStarted | kSuspended)) != 0 ? B_THREAD_SUSPENDED
			                  : k.state == KAOS_THREAD_BLOCKED             ? B_THREAD_WAITING
			                                                               : B_THREAD_RUNNING,
			         .priority = t->priority,
			         .sem = -1,
			         .user_time = static_cast<bigtime_t>(k.cpu_time_ns / 1000),
			         .kernel_time = 0,
			         .stack_base = t->stack_base + t->guard_size,
			         .stack_end = t->stack_base + t->guard_size + t->stack_size};
		    copy_name(info->name, t->name);
	    },
	    info);
	return info->thread != 0 ? B_OK : B_BAD_THREAD_ID;
}

status_t send_data(thread_id id, int32 code, const void* buffer, size_t size)
{
	if (buffer == nullptr && size != 0) {
		return B_BAD_VALUE;
	}
	const port_id p = mailbox_of(id, true);
	if (p < 0) {
		return p;
	}
	const status_t s = write_from(p, this_note().koid, code, buffer, size);
	return s == B_BAD_PORT_ID ? B_BAD_THREAD_ID : s;
}
int32 receive_data(thread_id* sender, void* buffer, size_t size)
{
	const port_id p = mailbox_of(this_note().koid, true);
	int32 code = 0;
	const ssize_t n = p < 0 ? p : read_with_sender(p, sender, &code, buffer, size);
	return n < 0 ? static_cast<int32>(n) : code;
}
bool has_data(thread_id id)
{
	const port_id p = mailbox_of(id, false);
	return p > 0 && port_count(p) > 0;
}

nanotime_t system_time_nsecs(void)
{
	return static_cast<nanotime_t>(monotonic_ns());
}
bigtime_t system_time(void)
{
	return static_cast<bigtime_t>(monotonic_ns() / 1000);
}
unsigned long real_time_clock(void)
{
	return realtime_ns() / 1'000'000'000;
}
bigtime_t real_time_clock_usecs(void)
{
	return static_cast<bigtime_t>(realtime_ns() / 1000);
}
status_t snooze(bigtime_t amount)
{
	return snooze_etc(amount, B_SYSTEM_TIMEBASE, B_RELATIVE_TIMEOUT);
}
status_t snooze_until(bigtime_t time, int time_base)
{
	return snooze_etc(time, time_base, B_ABSOLUTE_TIMEOUT);
}
status_t snooze_etc(bigtime_t amount, int time_base, uint32 flags)
{
	if (time_base != B_SYSTEM_TIMEBASE) {
		return B_BAD_VALUE;
	}
	const uint64_t until = deadline_of(flags, amount);
	sleep_until(until == sync::kNoLimit ? UINT64_MAX : until);
	return B_OK;
}

} // extern "C"
