// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A thread as libroot knows it (LLD-10.1 §3.3): the record below the thread's control block, and
// the table that finds it by koid.
#pragma once

#include "../root.hpp"

#include <kaos/rld.h>
#include <pthread.h>
#include <signal.h>

struct __kaos_thread {
	uint32_t exit_word; // the kernel's: 1 at any end of the thread
	uint32_t state;     // kJoining and the others, as bits
	void* (*start)(void*);
	int (*start_c11)(void*); // or this one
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
	stack_t alternate_stack;
	void* fault;
	kaos_handle_t poll_set; // LLD-10.4 §4.6
	struct KeyValue* keys;  // PTHREAD_KEYS_MAX of them, from the first pthread_setspecific on
	struct ThreadDestructor* destructors;
	void* mailbox; // send_data's
	void* locale;  // uselocale's; null: the global one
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

// keys.cpp
void run_key_destructors(Thread* t);

} // namespace kaos::root
