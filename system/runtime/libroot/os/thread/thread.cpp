// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Making, ending and joining threads (LLD-10.1 §4.7).
#include "thread.hpp"

#include "../kernel/kit.hpp"
#include "../signal/interrupt.hpp"
#include "../signal/signal.hpp"
#include "priority.hpp"
#include "table.hpp"

#include <limits.h>
#include <sched.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <threads.h>
#include <time.h>
#include <unistd.h>

using namespace kaos::root;

// A thread_local object to destroy, newest first.
struct ThreadDestructor {
	ThreadDestructor* before;
	void (*destroy)(void*);
	void* object;
	void* image; // holds it in memory until then
};

struct ExitCallback {
	ExitCallback* before;
	void (*callback)(void*);
	void* data;
};

namespace {

constexpr size_t kStackDefault = size_t{1024} * 1024;
constexpr size_t kStackLeast = size_t{64} * 1024; // of one that is not the program's own
constexpr size_t kGuardDefault = size_t{64} * 1024;

constinit ThreadTable g_threads;
constinit uint32_t g_count = 1; // user threads that have not ended

constinit Lock g_lock; // over the rest, and the freeing of any record
constinit Thread* g_detached = nullptr;
constinit uint64_t g_ended_cpu_ns = 0;

// What native threads ended with that nobody has waited for: the last of them.
struct Ended {
	kaos_koid_t koid = 0;
	int32_t status = 0;
};
constexpr uint32_t kEndedKept = 64;
constinit Ended g_ended[kEndedKept];
constinit uint32_t g_ended_next = 0;

// Message pages: eager memory, which the kernel can read at any moment.
struct MessageChunk {
	static constexpr uint32_t kPages = 16;
	kaos_handle_t memory = 0;
	uint64_t base = 0;
	uint32_t used = 0;
};
constexpr uint32_t kMessageChunks = 256;
constexpr uint32_t kNoPage = UINT32_MAX;
constinit MessageChunk g_messages[kMessageChunks];

uint32_t take_message_page()
{
	const Hold l(g_lock);
	for (uint32_t i = 0; i < kMessageChunks; i++) {
		MessageChunk& c = g_messages[i];
		if (c.memory == 0) {
			const kaos_handle_t m =
			    call(KAOS_SYS_MEM_CREATE, MessageChunk::kPages, KAOS_MEM_EAGER).r1;
			c.base = m != 0 ? call(KAOS_SYS_VM_MAP, g_team.domain, m, 0, MessageChunk::kPages, 0,
			                       uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE)
			                      .r1
			                : 0;
			if (c.base == 0) {
				(void)call(KAOS_SYS_CAP_CLOSE, m);
				return kNoPage;
			}
			c.memory = m;
		}
		if (c.used != (1u << MessageChunk::kPages) - 1) {
			const auto free = static_cast<uint32_t>(__builtin_ctz(~c.used));
			c.used |= 1u << free;
			return i * MessageChunk::kPages + free;
		}
	}
	return kNoPage;
}

void give_message_page(uint32_t page)
{
	if (page != kNoPage) {
		const Hold l(g_lock);
		g_messages[page / MessageChunk::kPages].used &= ~(1u << page % MessageChunk::kPages);
	}
}

ThreadTable::Chunk* more_table()
{
	void* at = nullptr;
	return map_anonymous(sizeof(ThreadTable::Chunk), PROT_READ | PROT_WRITE, at) == 0
	           ? static_cast<ThreadTable::Chunk*>(at)
			   : nullptr;
}

uint64_t cpu_ns(kaos_handle_t thread)
{
	kaos_thread_info info{};
	(void)call(KAOS_SYS_THREAD_INFO, thread, to_word(&info));
	return info.cpu_time_ns;
}

bool ended(const Thread* t)
{
	return __atomic_load_n(&t->exit_word, __ATOMIC_ACQUIRE) != 0;
}

// What a thread had, that has ended or never ran.
void release(Thread* t)
{
	uint32_t state = 0;
	while (((state = __atomic_load_n(&t->state, __ATOMIC_ACQUIRE)) & kKilling) != 0) {
		(void)call(KAOS_SYS_ADDR_WAIT, to_word(&t->state), state, kForever);
	}
	if (t->handle != 0) {
		const Hold l(g_lock); // team_cpu_ns() goes through the records
		g_ended_cpu_ns += cpu_ns(t->handle);
		g_threads.remove(t->koid);
	}
	(void)call(KAOS_SYS_CAP_CLOSE, t->handle);
	(void)call(KAOS_SYS_CAP_CLOSE, t->context);
	(void)call(KAOS_SYS_CAP_CLOSE, t->poll_set);
	(void)call(KAOS_SYS_CAP_CLOSE, t->poll_signal);
	if (t->owns_stack) {
		(void)munmap(t->stack_base, t->guard_size + t->stack_size);
	}
	free(t->keys);
	while (ExitCallback* const c = t->callbacks) { // a killed one's
		t->callbacks = c->before;
		free(c);
	}
	give_message_page(t->message_page);
	KaosTlsArea area = t->tls_area; // `t` lies in it
	__kaos_rld_tls_destroy(&area);
}

// A killed thread has not counted itself out.
void count_out_if_killed(const Thread* t)
{
	if ((__atomic_load_n(&t->state, __ATOMIC_ACQUIRE) & kFinished) == 0) {
		uncount_mask(t);
		__atomic_fetch_sub(&g_count, 1, __ATOMIC_ACQ_REL);
	}
}

int32_t native_result(const Thread* t)
{
	return (__atomic_load_n(&t->state, __ATOMIC_ACQUIRE) & kFinished) != 0
	           ? static_cast<int32_t>(reinterpret_cast<intptr_t>(t->result))
			   : B_INTERRUPTED;
}

// Frees the detached threads that have ended, and the native ones that nobody waits for. Whoever is
// killed meanwhile ends after it: what it took out of the list is known to nobody else.
void sweep()
{
	enter_critical();
	Thread* gone = nullptr;
	{
		const Hold l(g_lock);
		for (Thread** at = &g_detached; *at != nullptr;) {
			Thread* const t = *at;
			if (ended(t) && (__atomic_load_n(&t->state, __ATOMIC_ACQUIRE) & kJoining) == 0) {
				if ((t->state & kNative) != 0) {
					g_ended[g_ended_next++ % kEndedKept] = {t->koid, native_result(t)};
				}
				__atomic_fetch_or(&t->state, kJoining,
				                  __ATOMIC_ACQ_REL); // wait_for() still finds it
				*at = t->next;
				t->next = gone;
				gone = t;
			} else {
				at = &t->next;
			}
		}
	}
	while (gone != nullptr) {
		Thread* const t = gone;
		gone = t->next;
		count_out_if_killed(t);
		release(t);
	}
	leave_critical();
}

void add_detached(Thread* t)
{
	const Hold l(g_lock);
	t->next = g_detached;
	g_detached = t;
}

// One that is joined after all.
void remove_detached(Thread* t)
{
	const Hold l(g_lock);
	for (Thread** at = &g_detached; *at != nullptr; at = &(*at)->next) {
		if (*at == t) {
			*at = t->next;
			return;
		}
	}
}

// Nobody is sent to any more, and those that wait to send are told.
void close_mailbox(Thread* t)
{
	int32_t mailbox = 0;
	{
		const Hold l(g_lock);
		mailbox = t->mailbox;
		t->mailbox = -1;
	}
	if (mailbox > 0) {
		(void)delete_port(mailbox);
	}
}

[[noreturn]] void end_thread()
{
	Thread* const t = self();
	while (ExitCallback* const c = t->callbacks) {
		t->callbacks = c->before;
		c->callback(c->data);
		free(c);
	}
	close_mailbox(t);
	run_thread_destructors();
	run_key_destructors(t);
	sweep();
	// Our own service threads would keep the team alive after the program's last one.
	// Not killed between the two, and never let go again: it would be counted out twice, or never.
#ifndef KAOS_ROOT_FLAW_COUNTED_TWICE
	enter_critical();
#endif
	if (__atomic_fetch_sub(&g_count, 1, __ATOMIC_ACQ_REL) == 1) {
		exit(0);
	}
#ifdef KAOS_ROOT_FLAW_COUNTED_TWICE
	usleep(1000); // so that a kill does come in between
#endif
	uncount_mask(t);
	__atomic_fetch_or(&t->state, kFinished, __ATOMIC_RELEASE);
	for (;;) {
		(void)call(KAOS_SYS_THREAD_EXIT, 0);
	}
}

// A new thread's first function.
[[noreturn]] void thread_main(Thread* t)
{
	if ((__atomic_load_n(&t->state, __ATOMIC_ACQUIRE) & kEndAtStart) != 0) {
		end_killed_thread();
	}
	t->result = t->start_c11 != nullptr
	                ? reinterpret_cast<void*>(static_cast<intptr_t>(t->start_c11(t->argument)))
	            : t->start_native != nullptr
	                ? reinterpret_cast<void*>(static_cast<intptr_t>(t->start_native(t->argument)))
	                : t->start(t->argument);
	end_thread();
}

int make_stack(Thread* t, const pthread_attr_t* attr)
{
	void* given = nullptr;
	size_t size = kStackDefault, guard = kGuardDefault;
	if (attr != nullptr) {
		(void)pthread_attr_getstack(attr, &given, &size);
		(void)pthread_attr_getguardsize(attr, &guard);
	}
	if (size < PTHREAD_STACK_MIN) {
		return EINVAL;
	}
	if (given != nullptr) {
		t->stack_base = static_cast<char*>(given);
		t->stack_size = size;
		return 0;
	}
	// A path is walked with some 40 KiB of buffers, and frames come only when they are touched.
	size = size < kStackLeast ? kStackLeast : round_pages(size) * kPage;
	guard = round_pages(guard) * kPage;
	void* at = nullptr;
	if (size + guard < size || map_anonymous(guard + size, PROT_READ | PROT_WRITE, at) != 0) {
		return EAGAIN;
	}
	t->stack_base = static_cast<char*>(at);
	t->stack_size = size;
	t->guard_size = guard;
	t->owns_stack = true;
	return guard == 0 || mprotect(at, guard, PROT_NONE) == 0 ? 0 : EAGAIN;
}

int create(Thread* t, const pthread_attr_t* attr)
{
	if (const int r = make_stack(t, attr); r != 0) {
		return r;
	}
	t->message_page = take_message_page();
	if (t->message_page == kNoPage) {
		return EAGAIN;
	}
	const MessageChunk& c = g_messages[t->message_page / MessageChunk::kPages];
	const uint32_t page = t->message_page % MessageChunk::kPages;
	kaos_tcb* const tcb = tcb_of(t);
	tcb->msg_page = reinterpret_cast<void*>(c.base + uint64_t{page} * kPage);
	memcpy(t->name, self()->name, sizeof t->name);

	kaos_thread_args args{};
	bool own = false;
	args.sched = context_for(t->priority, own);
	if (args.sched == 0) {
		return EAGAIN;
	}
	t->context = own ? args.sched : 0;
	args.pc = reinterpret_cast<uint64_t>(thread_main);
	args.sp = (to_word(t->stack_base) + t->guard_size + t->stack_size) / 16 * 16;
	args.tp = to_word(t->tls_area.tp);
	args.arg0 = to_word(t);
	args.msg_memory = c.memory;
	args.msg_page = page;
	memcpy(args.name, t->name, sizeof args.name);
	args.exit_word = to_word(&t->exit_word);
	kaos_cap_info info{};
	const kaos_sysret made = call(KAOS_SYS_THREAD_CREATE, g_team.domain, to_word(&args));
	if (made.status != KAOS_OK) {
		return EAGAIN;
	}
	(void)call(KAOS_SYS_CAP_INFO, made.r1, to_word(&info));
	t->koid = tcb->koid = info.koid;
	t->note.koid = static_cast<int64_t>(info.koid);
	if (!g_threads.add(t->koid, t, more_table)) {
		(void)call(KAOS_SYS_CAP_CLOSE, made.r1, KAOS_CAP_CLOSE_DESTROY);
		return EAGAIN;
	}
	t->handle = tcb->thread = made.r1;
	return 0;
}

// A record with nothing but its thread-local storage; null: no memory.
Thread* make_record(void* argument)
{
	sweep();
	KaosTlsArea area{};
	if (__kaos_rld_tls_create(&area) != KAOS_OK) {
		return nullptr;
	}
	Thread* const t = thread_of(area.tp);
	t->tls_area = area;
	t->argument = argument;
	t->message_page = kNoPage;
	t->signal_mask = self()->signal_mask;
	t->priority = self()->priority;
	return t;
}

// 0, or EAGAIN: the team is ending. Nobody will join this thread, and the end frees it.
int start(Thread* t)
{
	__atomic_fetch_add(&g_count, 1, __ATOMIC_RELAXED);
	count_mask(t);
	if (call(KAOS_SYS_THREAD_START, t->handle).status == KAOS_OK) {
		return 0;
	}
	uncount_mask(t);
	__atomic_fetch_sub(&g_count, 1, __ATOMIC_RELAXED);
	return EAGAIN;
}

int create(Thread** out, const pthread_attr_t* attr, void* (*start_posix)(void*),
           int (*start_c11)(void*), void* argument)
{
	Thread* const t = make_record(argument);
	if (t == nullptr) {
		return EAGAIN;
	}
	t->start = start_posix;
	t->start_c11 = start_c11;
	int detached = PTHREAD_CREATE_JOINABLE;
	if (attr != nullptr) {
		(void)pthread_attr_getdetachstate(attr, &detached);
	}
	if (const int r = create(t, attr); r != 0) {
		release(t);
		return r;
	}
	*out = t; // before it can run, and before a detached one can be gone
	if (detached == PTHREAD_CREATE_DETACHED) {
		t->state = kDetached;
		add_detached(t);
	}
	return start(t);
}

int join(Thread* t, void** out)
{
	if (t == nullptr) {
		return ESRCH;
	}
	if (t == self()) {
		return EDEADLK;
	}
	enter_critical();
	const uint32_t was = __atomic_fetch_or(&t->state, kJoining, __ATOMIC_ACQ_REL);
	const bool mine = (was & (kJoining | kDetached)) == 0;
	this_note().joins = mine ? &t->state : nullptr;
	leave_critical();
	if (!mine) {
		return EINVAL;
	}
	while (!ended(t)) {
		(void)call(KAOS_SYS_ADDR_WAIT, to_word(&t->exit_word), 0, kForever);
	}
	enter_critical();
	this_note().joins = nullptr;
	const bool finished = (__atomic_load_n(&t->state, __ATOMIC_ACQUIRE) & kFinished) != 0;
	if (out != nullptr) {
		*out = finished ? t->result : PTHREAD_CANCELED;
	}
	count_out_if_killed(t);
	if ((t->state & kNative) != 0) {
		remove_detached(t);
	}
	release(t);
	leave_critical();
	return 0;
}

int detach(Thread* t)
{
	if (t == nullptr) {
		return ESRCH;
	}
	if ((__atomic_fetch_or(&t->state, kDetached, __ATOMIC_ACQ_REL) & (kJoining | kDetached)) != 0) {
		return EINVAL;
	}
	if ((t->state & kNative) == 0) { // those are in the list from the start
		add_detached(t);
	}
	return 0;
}

int c11_result(int error)
{
	return error == 0 ? thrd_success : error == EAGAIN ? thrd_nomem : thrd_error;
}

} // namespace

namespace kaos::root {

void threads_start()
{
	const kaos_startup_header& h = g_team.startup.header();
	Thread* const t = self();
	const kaos_tcb* const tcb = kaos_this_tcb();
	t->stack_base = reinterpret_cast<char*>(h.stack_base);
	t->stack_size = h.stack_size;
	t->message_page = kNoPage;
	t->handle = tcb->thread;
	t->koid = tcb->koid;
	t->note.koid = static_cast<int64_t>(tcb->koid);
	priorities_start();
	t->priority = first_priority();
	t->tls_area.tp = tcb->self;
	kaos_thread_info info{};
	(void)call(KAOS_SYS_THREAD_INFO, t->handle, to_word(&info));
	memcpy(t->name, info.name, sizeof t->name - 1);
	(void)g_threads.add(t->koid, t, more_table); // the first pair: it cannot fail
}

bool start_helper(void* (*function)(void*), const char* name, size_t stack, int32_t priority)
{
	Thread* const t = make_record(nullptr);
	if (t == nullptr) {
		return false;
	}
	pthread_attr_t attr;
	(void)pthread_attr_init(&attr);
	(void)pthread_attr_setstacksize(&attr, stack);
	t->start = function;
	t->state = kHelper | kDetached;
	t->signal_mask = 0;
	t->priority = priority;
	if (create(t, &attr) != 0) {
		release(t);
		return false;
	}
	(void)pthread_setname_np(t, name);
	// Its stack is there before it runs: the one that serves faults must not have any.
	for (size_t at = t->guard_size; at < t->guard_size + t->stack_size; at += kPage) {
		const_cast<volatile char*>(t->stack_base)[at] = 0;
	}
	if (call(KAOS_SYS_THREAD_START, t->handle).status != KAOS_OK) {
		release(t);
		return false;
	}
	return true;
}

Thread* find_thread(kaos_koid_t koid)
{
	return static_cast<Thread*>(g_threads.find(koid));
}

uint64_t team_cpu_ns()
{
	const Hold l(g_lock);
	uint64_t total = g_ended_cpu_ns;
	g_threads.each([&](void* t) { total += cpu_ns(static_cast<Thread*>(t)->handle); });
	return total;
}

void run_thread_destructors()
{
	Thread* const t = self();
	while (ThreadDestructor* const d = t->destructors) {
		t->destructors = d->before;
		d->destroy(d->object);
		__kaos_rld_hold(d->image, -1);
		free(d);
	}
}

ThreadNote& this_note()
{
	return self()->note;
}
void enter_critical()
{
	sync::Sys::enter();
}
void leave_critical()
{
	sync::Sys::leave();
}
// Killed: no destructor runs, and nothing says that it finished.
[[noreturn]] void end_killed_thread()
{
	for (;;) {
		(void)call(KAOS_SYS_THREAD_EXIT, 0);
	}
}
void undo_waits(ThreadNote& note)
{
	if (sync::Blocked* const b = __atomic_exchange_n(&note.blocked, nullptr, __ATOMIC_ACQUIRE)) {
		b->undo(b);
	}
	if (Interrupt* const wait = note.interrupt; wait != nullptr) {
		note.interrupt = nullptr;
		Interrupt::forget(wait);
	}
	if (uint32_t* const state = note.joins; state != nullptr) {
		note.joins = nullptr;
		__atomic_fetch_and(state, ~kJoining, __ATOMIC_ACQ_REL); // another may wait for that one
	}
	const uint32_t use = note.use;
	note.use = kUsesNothing;
	if (use == kUsesSem) {
		leave_sem(note.used);
	} else if (use == kUsesPort) {
		leave_port(note.used);
	}
}

int64_t spawn(int32_t (*function)(void*), const char* name, int32_t priority, void* argument)
{
	Thread* const t = make_record(argument);
	if (t == nullptr) {
		return B_NO_MEMORY;
	}
	t->start_native = function;
	t->priority = priority::clamp(priority);
	if (create(t, nullptr) != 0) {
		release(t);
		return B_NO_MORE_THREADS;
	}
	(void)pthread_setname_np(t, name);
	t->state = kNative | kNotStarted;
	const auto id = static_cast<int64_t>(t->koid);
	add_detached(t);
	return id;
}

int32_t resume(kaos_koid_t koid)
{
	const Hold l(g_lock);
	Thread* const t = find_thread(koid);
	if (t == nullptr || ended(t)) {
		return B_BAD_THREAD_ID;
	}
	uint32_t* const state = &t->state;
	const uint32_t was =
	    __atomic_fetch_and(state, ~(kNotStarted | kSuspended | kByItself), __ATOMIC_ACQ_REL);
	if ((was & kNotStarted) != 0) {
		return start(t) == 0 ? B_OK : B_NO_MORE_THREADS;
	}
	if ((was & kSuspended) == 0) {
		return B_BAD_THREAD_STATE;
	}
	if ((was & kByItself) != 0) {
		(void)call(KAOS_SYS_ADDR_WAKE, to_word(state), 0);
	} else {
		(void)call(KAOS_SYS_DEBUG, KAOS_DEBUG_OP_RESUME, t->handle);
	}
	return B_OK;
}

// Stops `t` and looks where: never in a lock of libroot's own, which all the others would then
// wait for. Under g_lock, so it can wait for that one, and is let go for it.
bool stop_outside_locks(Thread* t)
{
	if (call(KAOS_SYS_DEBUG, KAOS_DEBUG_OP_STOP, t->handle).status != KAOS_OK) {
		return false;
	}
	for (kaos_regs r{}; !ended(t);) { // it has stopped when its registers can be read
		if (call(KAOS_SYS_DEBUG, KAOS_DEBUG_OP_REGS_GET, t->handle, to_word(&r)).status ==
		    KAOS_OK) {
			if (__atomic_load_n(&t->note.critical, __ATOMIC_ACQUIRE) == 0) {
				return true;
			}
			break;
		}
		sleep_until(monotonic_ns() + 20'000);
	}
	(void)call(KAOS_SYS_DEBUG, KAOS_DEBUG_OP_RESUME, t->handle);
	return false;
}

int32_t suspend(kaos_koid_t koid)
{
	Thread* const me = self();
	if (koid == me->koid) {
		uint32_t* const state = &me->state;
		uint32_t now = __atomic_or_fetch(state, kSuspended | kByItself, __ATOMIC_ACQ_REL);
		for (; (now & kByItself) != 0; now = __atomic_load_n(state, __ATOMIC_ACQUIRE)) {
			(void)call(KAOS_SYS_ADDR_WAIT, to_word(state), now, kForever);
		}
		return B_OK;
	}
	for (;; sleep_until(monotonic_ns() + 50'000)) {
		const Hold l(g_lock);
		Thread* const t = find_thread(koid);
		if (t == nullptr || ended(t)) {
			return B_BAD_THREAD_ID;
		}
		if ((__atomic_load_n(&t->state, __ATOMIC_ACQUIRE) & (kNotStarted | kSuspended)) != 0) {
			return B_OK;
		}
		if (stop_outside_locks(t)) {
			__atomic_fetch_or(&t->state, kSuspended, __ATOMIC_ACQ_REL);
			return B_OK;
		}
	}
}

// The thread is never ended while it holds an inner lock: it is told to end itself then. What it
// waited in is undone here, before anybody can free its stack.
int32_t kill(kaos_koid_t koid)
{
	if (koid == self()->koid) {
		close_mailbox(self());
		end_killed_thread();
	}
	Thread* t = nullptr;
	{
		const Hold l(g_lock);
		t = find_thread(koid);
		if (t == nullptr || ended(t)) {
			return B_BAD_THREAD_ID;
		}
		if ((__atomic_fetch_or(&t->state, kKilling, __ATOMIC_ACQ_REL) & kKilling) != 0) {
			return B_OK; // another is at it
		}
		if ((__atomic_load_n(&t->state, __ATOMIC_ACQUIRE) & kNotStarted) != 0) {
			__atomic_fetch_or(&t->state, kEndAtStart, __ATOMIC_ACQ_REL);
			__atomic_fetch_and(&t->state, ~kNotStarted, __ATOMIC_ACQ_REL);
			(void)start(t);
		}
	}
	uint32_t c = __atomic_load_n(&t->note.critical, __ATOMIC_ACQUIRE);
	while (!__atomic_compare_exchange_n(&t->note.critical, &c, c == 0 ? kDying : c | kToldTo, false,
	                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
	}
	if (c == 0) {
		(void)call(KAOS_SYS_THREAD_CTL, KAOS_THREAD_OP_KILL, t->handle, 0);
	}
	while (!ended(t)) {
		(void)call(KAOS_SYS_ADDR_WAIT, to_word(&t->exit_word), 0, kForever);
	}
	undo_waits(t->note);
	close_mailbox(t);
	uint32_t* const state = &t->state;
	__atomic_fetch_and(state, ~kKilling, __ATOMIC_ACQ_REL);
	(void)call(KAOS_SYS_ADDR_WAKE, to_word(state), 0); // the record may be gone
	return B_OK;
}

int32_t wait_for(kaos_koid_t koid, uint64_t deadline, int32_t* status)
{
	Thread* t = nullptr;
	bool to_start = false;
	{
		const Hold l(g_lock);
		t = find_thread(koid);
		for (const Ended& e : g_ended) { // swept, or just being
			if (e.koid == koid) {
				if (status != nullptr) {
					*status = e.status;
				}
				return B_OK;
			}
		}
		if (t == nullptr) {
			return B_BAD_THREAD_ID;
		}
		if (t == self()) {
			return B_WOULD_DEADLOCK;
		}
		if ((__atomic_fetch_or(&t->state, kJoining, __ATOMIC_ACQ_REL) & (kJoining | kDetached)) !=
		    0) {
			return B_BAD_THREAD_ID; // another gets it
		}
		this_note().joins = &t->state;
		to_start = (__atomic_load_n(&t->state, __ATOMIC_ACQUIRE) & (kNotStarted | kSuspended)) != 0;
	}
	if (to_start) {
		(void)resume(koid); // as BeOS does
	}
	while (!ended(t)) {
		if (call(KAOS_SYS_ADDR_WAIT, to_word(&t->exit_word), 0, deadline).status ==
		    KAOS_TIMED_OUT) {
			this_note().joins = nullptr;
			__atomic_fetch_and(&t->state, ~kJoining, __ATOMIC_ACQ_REL);
			return deadline == sync::kPoll ? B_WOULD_BLOCK : B_TIMED_OUT;
		}
	}
	if (status != nullptr) {
		*status = native_result(t);
	}
	enter_critical();
	this_note().joins = nullptr;
	count_out_if_killed(t);
	remove_detached(t);
	release(t);
	leave_critical();
	return B_OK;
}

bool on_exit(void (*callback)(void*), void* data)
{
	auto* const c = static_cast<ExitCallback*>(malloc(sizeof(ExitCallback)));
	if (c == nullptr) {
		return false;
	}
	Thread* const t = self();
	*c = {.before = t->callbacks, .callback = callback, .data = data};
	t->callbacks = c;
	return true;
}

int64_t find_named_thread(const char* name)
{
	const Hold l(g_lock);
	int64_t found = B_NAME_NOT_FOUND;
	g_threads.each([&](void* p) {
		const auto* const t = static_cast<const Thread*>(p);
		if (found < 0 && !ended(t) && strncmp(t->name, name, sizeof t->name - 1) == 0) {
			found = static_cast<int64_t>(t->koid);
		}
	});
	return found;
}

void with_thread(kaos_koid_t koid, void (*use)(Thread*, void*), void* context)
{
	const Hold l(g_lock);
	Thread* const t = find_thread(koid);
	use(t != nullptr && !ended(t) ? t : nullptr, context);
}

} // namespace kaos::root

extern "C" {

int __cxa_thread_atexit_impl(void (*destroy)(void*), void* object, void* image)
{
	auto* const d = static_cast<ThreadDestructor*>(malloc(sizeof(ThreadDestructor)));
	if (d == nullptr) {
		return -1;
	}
	Thread* const t = self();
	*d = {.before = t->destructors, .destroy = destroy, .object = object, .image = image};
	t->destructors = d;
	__kaos_rld_hold(image, 1);
	return 0;
}

int pthread_create(pthread_t* __restrict out, const pthread_attr_t* __restrict attr,
                   void* (*start)(void*), void* argument) noexcept
{
	return create(out, attr, start, nullptr, argument);
}

[[noreturn]] void pthread_exit(void* result) noexcept
{
	self()->result = result;
	end_thread();
}

int pthread_join(pthread_t t, void** out) noexcept
{
	return join(t, out);
}

int pthread_detach(pthread_t t) noexcept
{
	return detach(t);
}

pthread_t pthread_self(void) noexcept
{
	return self();
}

int pthread_equal(pthread_t a, pthread_t b) noexcept
{
	return a == b;
}

int pthread_setname_np(pthread_t t, const char* name) noexcept
{
	const size_t n = strlen(name);
	if (n >= sizeof t->name) {
		return ERANGE;
	}
	memcpy(t->name, name, n + 1);
	return kaos_root_status_to_errno(
	    call(KAOS_SYS_THREAD_CTL, KAOS_THREAD_OP_SET_NAME, t->handle, to_word(name), n).status);
}

int pthread_getname_np(pthread_t t, char* out, size_t size) noexcept
{
	const size_t n = strlen(t->name);
	if (n >= size) {
		return ERANGE;
	}
	memcpy(out, t->name, n + 1);
	return 0;
}

pthread_id_np_t pthread_getthreadid_np(void) noexcept
{
	return static_cast<pthread_id_np_t>(self()->koid);
}

int pthread_getattr_np(pthread_t t, pthread_attr_t* out) noexcept
{
	(void)pthread_attr_init(out);
	(void)pthread_attr_setdetachstate(
	    out, (__atomic_load_n(&t->state, __ATOMIC_RELAXED) & kDetached) != 0
	             ? PTHREAD_CREATE_DETACHED
				 : PTHREAD_CREATE_JOINABLE);
	(void)pthread_attr_setguardsize(out, t->guard_size);
	return pthread_attr_setstack(out, t->stack_base + t->guard_size, t->stack_size);
}

int pthread_attr_init(pthread_attr_t* attr) noexcept
{
	*attr = {};
	(void)pthread_attr_setdetachstate(attr, PTHREAD_CREATE_JOINABLE);
	(void)pthread_attr_setguardsize(attr, kGuardDefault);
	return pthread_attr_setstacksize(attr, kStackDefault);
}

int pthread_attr_setguardsize(pthread_attr_t* attr, size_t size) noexcept
{
	attr->__guardsize = size;
	return 0;
}

int pthread_attr_setstack(pthread_attr_t* attr, void* stack, size_t size) noexcept
{
	if (size < PTHREAD_STACK_MIN || to_word(stack) % 16 != 0) {
		return EINVAL;
	}
	attr->__stack = stack;
	attr->__stacksize = size;
	return 0;
}

pid_t gettid(void) noexcept
{
	return static_cast<pid_t>(self()->koid);
}

// BeOS's numbers: from 100 on a thread is real-time (HLD-03 §4.7).
int sched_get_priority_min(int policy) noexcept
{
	return policy == SCHED_OTHER                        ? 1
	       : policy == SCHED_FIFO || policy == SCHED_RR ? 100
	                                                    : fail(EINVAL);
}

int sched_get_priority_max(int policy) noexcept
{
	return policy == SCHED_OTHER                        ? 99
	       : policy == SCHED_FIFO || policy == SCHED_RR ? 120
	                                                    : fail(EINVAL);
}

int sched_yield(void) noexcept
{
	(void)call(KAOS_SYS_SCHED, KAOS_SCHED_OP_YIELD);
	return 0;
}

// ---- <threads.h> --------------------------------------------------------------------------------

int thrd_create(thrd_t* out, thrd_start_t start, void* argument) noexcept
{
	return c11_result(create(out, nullptr, nullptr, start, argument));
}

[[noreturn]] void thrd_exit(int result) noexcept
{
	pthread_exit(reinterpret_cast<void*>(static_cast<intptr_t>(result)));
}

int thrd_join(thrd_t t, int* out) noexcept
{
	void* result = nullptr;
	const int r = join(t, &result);
	if (r == 0 && out != nullptr) {
		*out = static_cast<int>(reinterpret_cast<intptr_t>(result));
	}
	return c11_result(r);
}

int thrd_detach(thrd_t t) noexcept
{
	return c11_result(detach(t));
}

thrd_t thrd_current(void) noexcept
{
	return self();
}

int thrd_equal(thrd_t a, thrd_t b) noexcept
{
	return a == b;
}

int thrd_sleep(const struct timespec* time, struct timespec* remaining) noexcept
{
	return clock_nanosleep(CLOCK_MONOTONIC, 0, time, remaining) == 0 ? 0 : -2;
}

void thrd_yield(void) noexcept
{
	(void)sched_yield();
}

} // extern "C"
