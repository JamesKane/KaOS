// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A thread as libroot knows it (LLD-10.1 §3.3): the record below the thread's control block, and
// the table that finds it by koid.
#pragma once

#include "../root.hpp"
#include "../sync/sys.hpp"

#include <kaos/rld.h>
#include <pthread.h>
#include <signal.h>

namespace kaos::root {

struct Disposition;

// What a fault leaves for the trampoline (LLD-10.2 §3.3). The fault thread writes it, while the
// thread waits.
struct FaultRecord {
	void* tcb; // tp's right value; the trampoline reads it and the next by their offsets
	uint64_t vlenb;
	kaos_regs regs;
	uint64_t words[8]; // the fault message
	const Disposition* disposition;
	int32_t signal, code;
	uint32_t entering; // 1 until the frame is built
};

} // namespace kaos::root

struct __kaos_thread {
	uint32_t exit_word; // the kernel's: 1 at any end of the thread
	uint32_t state;     // kJoining and the others, as bits
	void* (*start)(void*);
	int (*start_c11)(void*); // or this one
	int32_t (*start_native)(void*);
	void* argument;
	void* result;
	char* stack_base;  // of the guard, if there is one
	size_t stack_size; // without the guard
	size_t guard_size;
	bool owns_stack;
	uint32_t message_page; // its place in the pool
	kaos_handle_t handle;
	kaos_koid_t koid;
	uint64_t signal_mask; // LLD-10.2 §3
	uint64_t own_pending; // raised for this thread, which blocks them
	stack_t alternate_stack;
	kaos::root::FaultRecord fault;
	kaos_handle_t poll_set, poll_signal; // fd/asleep.cpp
	struct KeyValue* keys; // PTHREAD_KEYS_MAX of them, from the first pthread_setspecific on
	struct ThreadDestructor* destructors;
	int32_t mailbox;                // send_data's: a port, 0 none yet, -1 none any more
	int32_t priority;               // set_thread_priority's, as it was asked for
	kaos_handle_t context;          // of a priority from 20 on: this thread's own; else 0
	struct ExitCallback* callbacks; // on_exit_thread's, newest first
	kaos::root::ThreadNote note;
	void* locale; // uselocale's; null: the global one
	KaosTlsArea tls_area;
	__kaos_thread* next; // among the detached
	char name[32];
};

namespace kaos::root {

using Thread = __kaos_thread;

static_assert(sizeof(Thread) <= KAOS_TCB_PRIVATE_SIZE);

inline constexpr uint32_t kJoining = 1 << 0;
inline constexpr uint32_t kDetached = 1 << 1;
inline constexpr uint32_t kFinished = 1 << 2; // it ended by itself, and `result` is right
inline constexpr uint32_t kNative = 1 << 3;   // spawn_thread's: freed when nobody waited for it
inline constexpr uint32_t kNotStarted = 1 << 4;
inline constexpr uint32_t kEndAtStart = 1 << 5; // killed before it ran
inline constexpr uint32_t kKilling = 1 << 6;    // kill_thread() is at its record
inline constexpr uint32_t kHelper = 1 << 7;     // libroot's own: it does not keep the team alive

inline constexpr uint32_t kSuspended = 1 << 8;
inline constexpr uint32_t kByItself = 1 << 9; // it waits for the end of kSuspended

inline Thread* thread_of(void* tp)
{
	return reinterpret_cast<Thread*>(static_cast<char*>(tp) - KAOS_TCB_SIZE -
	                                 KAOS_TCB_PRIVATE_SIZE);
}
inline kaos_tcb* tcb_of(Thread* t)
{
	return reinterpret_cast<kaos_tcb*>(reinterpret_cast<char*>(t) + KAOS_TCB_PRIVATE_SIZE);
}
inline Thread* self()
{
	return thread_of(kaos_this_tcb()->self);
}

// Without a lock: the caller may be serving a thread that holds any of them. The record can go as
// soon as this returns, unless its thread cannot end meanwhile.
Thread* find_thread(kaos_koid_t koid);

// A thread of libroot's own, which never ends.
bool start_helper(void* (*start)(void*), const char* name, size_t stack, int32_t priority);

// For the Kernel Kit; status_t's values for an answer.
int64_t spawn(int32_t (*start)(void*), const char* name, int32_t priority, void* argument);
int32_t resume(kaos_koid_t koid);
int32_t suspend(kaos_koid_t koid);
int32_t kill(kaos_koid_t koid);
int32_t wait_for(kaos_koid_t koid, uint64_t deadline, int32_t* status);
bool on_exit(void (*callback)(void*), void* data);
int64_t find_named_thread(const char* name);
// Under the lock that keeps the records, with null for a thread that is not there or has ended.
void with_thread(kaos_koid_t koid, void (*use)(Thread*, void*), void* context);

// keys.cpp
void run_key_destructors(Thread* t);

} // namespace kaos::root
