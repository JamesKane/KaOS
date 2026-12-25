// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Dispositions, masks, sending, and the signal thread (LLD-10.2 §4.1 to §4.4, §4.6, §4.7).
#include "../spawn/children.hpp"
#include "../spawn/outside.hpp"
#include "../thread/priority.hpp"
#include "interrupt.hpp"
#include "signal.hpp"

#include <kaos/crash.h>
#include <stdlib.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

using namespace kaos::root;

namespace kaos::root {

namespace {

constexpr uint64_t kLook = 1;                 // the control signal's bit 0: look again
constexpr uint64_t kNever = UINT64_MAX;       // no alarm
constexpr size_t kStack = size_t{256} * 1024; // programs' handlers run on it
constexpr uint64_t kUncatchable = bit_of(SIGKILL) | bit_of(SIGSTOP);
// What happens without a handler (§2.1). Nothing stops a team yet: that comes with P2.shell.
constexpr uint64_t kNothing = bit_of(SIGURG) | bit_of(SIGCHLD) | bit_of(SIGIO) | bit_of(SIGWINCH) |
                              bit_of(SIGINFO) | bit_of(SIGCONT) | bit_of(SIGSTOP) |
                              bit_of(SIGTSTP) | bit_of(SIGTTIN) | bit_of(SIGTTOU);

constinit const Disposition g_default{{.handler = nullptr}, 0, 0, nullptr};
constinit Disposition g_ignored{{.handler = nullptr}, 0, 0, nullptr}; // SIG_IGN, at the start
constinit const Disposition* g_action[kSignals]{};
constinit Lock g_action_lock; // over changes of them, and the list
constinit const Disposition* g_made = nullptr;

constinit Pending g_pending;
constinit Lock g_start_lock;
constinit uint32_t g_listening = 0;
constinit kaos_handle_t g_control = 0, g_set = 0;

constinit uint32_t g_event = 0, g_handled = 0, g_firm = 0;

constinit Lock g_alarm_lock;
constinit uint64_t g_alarm_at = kNever, g_alarm_every = 0;

bool valid(int n)
{
	return n > 0 && n < kSignals;
}

uint64_t& own_pending()
{
	return self()->own_pending;
}

void put_bit(uint64_t& word, int n, bool on)
{
	if (on) {
		__atomic_fetch_or(&word, bit_of(n), __ATOMIC_SEQ_CST);
	} else {
		__atomic_fetch_and(&word, ~bit_of(n), __ATOMIC_SEQ_CST);
	}
}

[[noreturn]] void die(int n)
{
	for (;;) {
		(void)call(KAOS_SYS_DOMAIN_KILL, g_team.domain,
		           KAOS_EXIT_SIGNALED + static_cast<uint64_t>(n));
		(void)call(KAOS_SYS_THREAD_EXIT, 0);
	}
}

bool listening()
{
	return __atomic_load_n(&g_listening, __ATOMIC_SEQ_CST) != 0;
}

// Takes what was sent from outside. `g_control` is there from the start or not used before.
void collect()
{
	const kaos_handle_t control = __atomic_load_n(&g_control, __ATOMIC_ACQUIRE);
	if (control == 0) {
		return;
	}
	const kaos_sysret r = call(KAOS_SYS_SIGNAL_WAIT, control, ~uint64_t{0}, 1 /* no wait */);
	if (r.status != KAOS_OK) {
		return;
	}
	// The group form goes on to the children first: it may end this team (LLD-10.3 §4.5).
	const uint64_t to_group = r.r1 >> 32 & kAllSignals;
#ifndef KAOS_ROOT_FLAW_KEEPS_GROUP
	for (uint64_t b = to_group; b != 0; b &= b - 1) {
		(void)signal_group(my_group(), __builtin_ctzll(b));
	}
#endif
	if (const uint64_t sent = (r.r1 & kAllSignals) | to_group; sent != 0) {
		g_pending.post(sent);
		event_raise(); // for sigwait()
	}
}

// What the parent has to know while nothing listens here (§4.3): signals that nobody takes. Each
// thread looks again after it has written, so the last one leaves what is so.
void tell_blocked(uint64_t changed)
{
	uint64_t& word = team_page().ignored;
	for (uint64_t b = listening() ? 0 : changed & kAllSignals; b != 0; b &= b - 1) {
		const int n = __builtin_ctzll(b);
		const uint64_t bit = bit_of(n) << kBlockedShift;
		for (;;) {
			const bool blocked = !g_pending.open(n);
			if (((__atomic_load_n(&word, __ATOMIC_SEQ_CST) & bit) != 0) == blocked) {
				break;
			}
			if (blocked) {
				__atomic_fetch_or(&word, bit, __ATOMIC_SEQ_CST);
			} else {
				__atomic_fetch_and(&word, ~bit, __ATOMIC_SEQ_CST);
			}
		}
	}
}

// The signal thread is to look at what waits.
void nudge()
{
	(void)call(KAOS_SYS_SIGNAL_RAISE, g_control, kLook);
}

const Disposition* make(const Disposition& like)
{
	for (const Disposition* d = g_made; d != nullptr; d = d->next) {
		if (d->handler == like.handler && d->mask == like.mask && d->flags == like.flags) {
			return d;
		}
	}
	auto* const d = static_cast<Disposition*>(malloc(sizeof(Disposition)));
	if (d != nullptr) {
		*d = like;
		d->next = g_made;
		g_made = d;
	}
	return d;
}

// Its action, on this thread, with the mask that belongs to it.
void act(int n, siginfo_t& info)
{
	const Disposition* d = action_of(n);
	if (d->is_ignored() || (d->is_default() && (kNothing & bit_of(n)) != 0)) {
		return;
	}
	if (d->is_default()) {
		die(n);
	}
	if ((d->flags & SA_RESETHAND) != 0) {
		// Whoever puts the default back is the one who calls it.
		if (!__atomic_compare_exchange_n(&g_action[n], &d, &g_default, false, __ATOMIC_ACQ_REL,
		                                 __ATOMIC_ACQUIRE)) {
			return act(n, info);
		}
	}
	const uint64_t before = self()->signal_mask;
	set_mask(before | d->mask | ((d->flags & SA_NODEFER) != 0 ? 0 : bit_of(n)));
	ucontext_t context{};
	context.uc_sigmask.__signals[0] = before;
	call_handler(*d, n, info, context);
	set_mask(before);
}

void tell_child(siginfo_t& info)
{
	int64_t pid = 0;
	if (info.si_signo == SIGCHLD && last_child(pid, info.si_code, info.si_status)) {
		info.si_pid = static_cast<pid_t>(pid);
	}
}

// Every signal that waits and that some thread takes.
void deliver(uint64_t among)
{
	while (const int n = g_pending.next(among)) {
		siginfo_t info{};
		info.si_signo = n;
		info.si_code = SI_USER;
		info.si_uid = 1000;
		tell_child(info);
		act(n, info);
	}
}

// Takes SIGALRM's time. The next one, or never.
uint64_t alarms()
{
	const Hold l(g_alarm_lock);
	const uint64_t now = monotonic_ns();
	if (g_alarm_at <= now) {
		// Those that were missed are one.
		g_alarm_at = g_alarm_every == 0
		                 ? kNever
		                 : g_alarm_at + ((now - g_alarm_at) / g_alarm_every + 1) * g_alarm_every;
		g_pending.post(bit_of(SIGALRM));
		event_raise();
	}
	return g_alarm_at;
}

void* signal_thread(void*)
{
	for (;;) {
		const uint64_t alarm = alarms(), child = children_look(g_set);
		const uint64_t next = alarm < child ? alarm : child;
		collect();
		deliver(kAllSignals);
		kaos_wait_event events[8];
		const kaos_sysret r = call(KAOS_SYS_WAITSET_WAIT, g_set, to_word(events), 8,
		                           next == kNever ? kForever : next);
		for (uint64_t i = 0; r.status == KAOS_OK && i < r.r1; i++) {
			if (events[i].cookie == kKeyboardCookie) {
				keyboard_signals();
			} else if (events[i].cookie != 0) { // 0: the control signal
				child_ended(static_cast<int64_t>(events[i].cookie), g_set);
			}
		}
	}
}

// To the team, from one of its own threads: whichever takes it, or it waits.
int post(int n)
{
	const Disposition* const d = action_of(n);
	if (d->is_handler() && !signal_thread_ensure()) {
		return EAGAIN;
	}
	g_pending.post(bit_of(n));
	event_raise();
	if (listening()) {
		nudge();
	} else {
		deliver(bit_of(n)); // no handler: the default can be done here
	}
	return 0;
}

struct Alarm {
	uint64_t left, every;
};

int set_alarm(uint64_t in_ns, uint64_t every_ns, Alarm& was)
{
	if (in_ns != 0 && !signal_thread_ensure()) {
		return EAGAIN;
	}
	{
		const Hold l(g_alarm_lock);
		const uint64_t now = monotonic_ns();
		was = {.left = g_alarm_at == kNever ? 0
		               : g_alarm_at > now   ? g_alarm_at - now
		                                    : 1,
		       .every = g_alarm_every};
		g_alarm_at = in_ns == 0 || in_ns > kNever - 1 - now ? kNever : now + in_ns;
		g_alarm_every = in_ns == 0 ? 0 : every_ns;
	}
	if (in_ns != 0) {
		nudge();
	}
	return 0;
}

bool to_ns(const timeval& t, uint64_t& ns)
{
	if (t.tv_sec < 0 || t.tv_usec < 0 || t.tv_usec >= 1'000'000) {
		return false;
	}
	ns = __builtin_mul_overflow(static_cast<uint64_t>(t.tv_sec), 1'000'000'000, &ns) ||
	             __builtin_add_overflow(ns, static_cast<uint64_t>(t.tv_usec) * 1000, &ns)
	         ? kNever
	         : ns;
	return true;
}
timeval to_timeval(uint64_t ns)
{
	const uint64_t us = ns / 1000 + (ns % 1000 != 0 ? 1 : 0);
	timeval t{};
	t.tv_sec = static_cast<time_t>(us / 1'000'000);
	t.tv_usec = static_cast<suseconds_t>(us % 1'000'000);
	return t;
}

// One of `set` that waits for this thread or for the team; 0: none.
int take_one(uint64_t set)
{
	uint64_t& own = own_pending();
	collect();
	for (uint64_t b = set & kAllSignals; b != 0; b &= b - 1) {
		const uint64_t bit = b & -b;
		if ((__atomic_fetch_and(&own, ~bit, __ATOMIC_SEQ_CST) & bit) != 0 ||
		    g_pending.take(bit) != 0) {
			return __builtin_ctzll(bit);
		}
	}
	return 0;
}

// sigwait() and its like: a signal's number, or an errno value, which is below zero.
int wait_for_one(uint64_t set, uint64_t until, bool may_end)
{
	if (!signal_thread_ensure()) { // it hears of those from outside
		return EAGAIN;
	}
	const Seen first = event_now();
	for (;;) {
		const Seen seen = event_now();
		if (const int n = take_one(set & ~kUncatchable); n != 0) {
			return n;
		}
		if (may_end && handler_ran(first)) {
			return EINTR;
		}
		if (until != kNever && monotonic_ns() >= until) {
			return EAGAIN;
		}
		event_wait(seen, until);
	}
}

} // namespace

const Disposition* action_of(int n)
{
	return __atomic_load_n(&g_action[n], __ATOMIC_ACQUIRE);
}

void signals_start()
{
	const kaos_startup_header& h = g_team.startup.header();
	g_ignored.handler = SIG_IGN;
	for (int n = 0; n < kSignals; n++) {
		g_action[n] = (h.signal_ignore & ~kUncatchable & bit_of(n)) != 0 ? &g_ignored : &g_default;
	}
	const kaos_startup_slot* const s = g_team.startup.find("signal");
	g_control = s != nullptr ? s->handle : 0;
	self()->signal_mask = h.signal_mask & kAllSignals & ~kUncatchable;
	count_mask(self());
}

bool signal_thread_ensure()
{
	if (listening()) {
		return true;
	}
	const Hold l(g_start_lock);
	if (listening()) {
		return true;
	}
	if (g_control == 0) {
		__atomic_store_n(&g_control, call(KAOS_SYS_SIGNAL_CREATE).r1, __ATOMIC_RELEASE);
	}
	if (g_set == 0) {
		g_set = call(KAOS_SYS_WAITSET_CREATE).r1;
	}
	if (g_control == 0 || g_set == 0 ||
	    call(KAOS_SYS_WAITSET_WATCH, g_set, g_control, ~uint64_t{0}, 0).status != KAOS_OK ||
	    !start_helper(signal_thread, "signals", kStack, first_priority())) {
		return false;
	}
	__atomic_store_n(&team_page().listening, 1, __ATOMIC_SEQ_CST);
	__atomic_store_n(&g_listening, 1, __ATOMIC_SEQ_CST);
	nudge(); // for what came to wait before
	return true;
}

kaos_handle_t control_signal()
{
	return __atomic_load_n(&g_control, __ATOMIC_ACQUIRE);
}
kaos_handle_t signal_set()
{
	return g_set;
}
void look_again()
{
	nudge();
}
void child_changed()
{
	g_pending.post(bit_of(SIGCHLD));
	event_raise();
}
bool ends_a_team(int n)
{
	return (kNothing & bit_of(n)) == 0;
}

// ---- Masks ----

void count_mask(const Thread* t)
{
	(void)g_pending.add_thread(t->signal_mask);
	tell_blocked(~t->signal_mask);
}
void uncount_mask(const Thread* t)
{
	g_pending.remove_thread(t->signal_mask);
	tell_blocked(~t->signal_mask);
}

void set_mask(uint64_t mask)
{
	Thread* const t = self();
	const uint64_t was = t->signal_mask, now = mask & kAllSignals & ~kUncatchable;
	t->signal_mask = now;
	if ((t->state & kHelper) != 0) {
		return;
	}
	const uint64_t first = g_pending.change(was, now);
	tell_blocked(was ^ now);
	if (first != 0) {
		if (listening()) {
			if ((g_pending.bits() & first) != 0) {
				nudge();
			}
		} else {
			collect();
			deliver(first);
		}
	}
	while (const uint64_t own = __atomic_load_n(&t->own_pending, __ATOMIC_ACQUIRE) & ~now) {
		const int n = __builtin_ctzll(own);
		__atomic_fetch_and(&t->own_pending, ~bit_of(n), __ATOMIC_ACQ_REL);
		raise_here(n, SI_USER);
	}
}

// ---- Acting ----

void call_handler(const Disposition& d, int n, siginfo_t& info, ucontext_t& context)
{
	const int error = errno;
	if ((d.flags & SA_SIGINFO) != 0) {
		d.action(n, &info, &context);
	} else {
		d.handler(n);
	}
	errno = error;
	if ((d.flags & SA_RESTART) == 0) {
		__atomic_fetch_add(&g_firm, 1, __ATOMIC_RELEASE);
	}
	__atomic_fetch_add(&g_handled, 1, __ATOMIC_RELEASE);
	event_raise();
	Interrupt::wake_all();
}

void raise_here(int n, int code)
{
	Thread* const t = self();
	if ((t->signal_mask & bit_of(n)) != 0) {
		__atomic_fetch_or(&t->own_pending, bit_of(n), __ATOMIC_ACQ_REL);
		return;
	}
	siginfo_t info{};
	info.si_signo = n;
	info.si_code = code;
	info.si_uid = 1000;
	info.si_pid = static_cast<pid_t>(g_team.koid);
	act(n, info);
}

void abort_handler()
{
	if (action_of(SIGABRT)->is_handler()) {
		set_mask(self()->signal_mask & ~bit_of(SIGABRT));
		raise_here(SIGABRT, SI_USER);
	}
}

// ---- Events ----

Seen event_now()
{
	const uint32_t event = __atomic_load_n(&g_event, __ATOMIC_ACQUIRE);
	return {.event = event,
	        .handled = __atomic_load_n(&g_handled, __ATOMIC_ACQUIRE),
	        .firm = __atomic_load_n(&g_firm, __ATOMIC_ACQUIRE)};
}
void event_raise()
{
	__atomic_fetch_add(&g_event, 1, __ATOMIC_ACQ_REL);
	(void)call(KAOS_SYS_ADDR_WAKE, to_word(&g_event), UINT32_MAX);
}
bool handler_ran(const Seen& before)
{
	return __atomic_load_n(&g_handled, __ATOMIC_ACQUIRE) != before.handled;
}
bool firm_handler_ran(const Seen& before)
{
	return __atomic_load_n(&g_firm, __ATOMIC_ACQUIRE) != before.firm;
}
void event_wait(const Seen& before, uint64_t until_ns)
{
	const uint64_t deadline = until_ns == kNever ? kForever : until_ns < 2 ? 2 : until_ns;
	(void)call(KAOS_SYS_ADDR_WAIT, to_word(&g_event), before.event, deadline);
}

} // namespace kaos::root

extern "C" {

// ---- Sets and masks -----------------------------------------------------------------------------

int sigemptyset(sigset_t* set) noexcept
{
	*set = {};
	return 0;
}
int sigfillset(sigset_t* set) noexcept
{
	set->__signals[0] = kAllSignals;
	return 0;
}
int sigaddset(sigset_t* set, int n) noexcept
{
	if (!valid(n)) {
		return fail(EINVAL);
	}
	set->__signals[0] |= bit_of(n);
	return 0;
}
int sigdelset(sigset_t* set, int n) noexcept
{
	if (!valid(n)) {
		return fail(EINVAL);
	}
	set->__signals[0] &= ~bit_of(n);
	return 0;
}
int sigismember(const sigset_t* set, int n) noexcept
{
	return valid(n) ? static_cast<int>(set->__signals[0] >> n & 1) : fail(EINVAL);
}

int pthread_sigmask(int how, const sigset_t* __restrict set, sigset_t* __restrict old) noexcept
{
	const uint64_t mask = self()->signal_mask;
	const uint64_t with = set != nullptr ? set->__signals[0] : 0;
	if (old != nullptr) {
		old->__signals[0] = mask;
	}
	if (set == nullptr) {
		return 0;
	}
	switch (how) {
	case SIG_BLOCK:
		set_mask(mask | with);
		return 0;
	case SIG_UNBLOCK:
		set_mask(mask & ~with);
		return 0;
	case SIG_SETMASK:
		set_mask(with);
		return 0;
	default:
		return EINVAL;
	}
}
int sigprocmask(int how, const sigset_t* __restrict set, sigset_t* __restrict old) noexcept
{
	const int r = pthread_sigmask(how, set, old);
	return r == 0 ? 0 : fail(r);
}

int sigpending(sigset_t* out) noexcept
{
	collect();
	out->__signals[0] = (g_pending.bits() | __atomic_load_n(&own_pending(), __ATOMIC_ACQUIRE)) &
	                    self()->signal_mask;
	return 0;
}

int sigaction(int n, const struct sigaction* __restrict act,
              struct sigaction* __restrict old) noexcept
{
	if (!valid(n) || (act != nullptr && (kUncatchable & bit_of(n)) != 0)) {
		return fail(EINVAL);
	}
	Disposition want{};
	if (act != nullptr) {
		want.handler = act->sa_handler;
		want.flags = act->sa_flags;
		want.mask = act->sa_mask.__signals[0] & kAllSignals & ~kUncatchable;
		const bool fault = (kFaultSignals & bit_of(n)) != 0;
		if (want.is_handler() && !(fault ? faults_ensure() : signal_thread_ensure())) {
			return fail(EAGAIN);
		}
	}
	const Hold l(g_action_lock);
	const Disposition* const was = action_of(n);
	if (act != nullptr && was->is_ignored()) { // what came while it was ignored is no more
		collect();
		(void)g_pending.take(bit_of(n));
	}
	if (act != nullptr) {
		const Disposition* const d = make(want);
		if (d == nullptr) {
			return fail(ENOMEM);
		}
		__atomic_store_n(&g_action[n], d, __ATOMIC_RELEASE);
		put_bit(team_page().caught, n, d->is_handler());
		put_bit(team_page().ignored, n, d->is_ignored());
		if (d->is_ignored() || (d->is_default() && (kNothing & bit_of(n)) != 0)) {
			(void)g_pending.take(bit_of(n));
		}
		bool any = false;
		for (uint64_t b = kFaultSignals; b != 0; b &= b - 1) {
			any = any || action_of(__builtin_ctzll(b))->is_handler();
		}
		if (was->is_handler() && !any) {
			faults_leave();
		}
	}
	if (old != nullptr) {
		*old = {};
		old->sa_handler = was->handler;
		old->sa_flags = was->flags;
		old->sa_mask.__signals[0] = was->mask;
	}
	return 0;
}

void (*signal(int n, void (*handler)(int)))(int) noexcept
{
	struct sigaction act{}, old{};
	act.sa_handler = handler;
	act.sa_flags = SA_RESTART;
	return reinterpret_cast<void (*)(int) noexcept>(sigaction(n, &act, &old) == 0 ? old.sa_handler
	                                                                              : SIG_ERR);
}

int sigaltstack(const stack_t* __restrict stack, stack_t* __restrict old) noexcept
{
	stack_t& have = self()->alternate_stack;
	const uint64_t sp = to_word(__builtin_frame_address(0));
	const bool set = have.ss_sp != nullptr;
	const bool on = set && sp - to_word(have.ss_sp) < have.ss_size;
	const stack_t was = have;
	if (stack != nullptr) {
		if (on) {
			return fail(EPERM);
		}
		if ((stack->ss_flags & ~SS_DISABLE) != 0) {
			return fail(EINVAL);
		}
		if ((stack->ss_flags & SS_DISABLE) != 0) {
			have = {};
		} else if (stack->ss_size < MINSIGSTKSZ) {
			return fail(ENOMEM);
		} else {
			have = *stack;
		}
	}
	if (old != nullptr) {
		*old = was;
		old->ss_flags = on ? SS_ONSTACK : set ? 0 : SS_DISABLE;
	}
	return 0;
}

// ---- Sending ------------------------------------------------------------------------------------

int raise(int n) noexcept
{
	if (!valid(n)) {
		return fail(EINVAL);
	}
	raise_here(n, SI_USER);
	return 0;
}

int pthread_kill(pthread_t to, int n) noexcept
{
	Thread* const t = to;
	if (n != 0 && !valid(n)) {
		return EINVAL;
	}
	if (__atomic_load_n(&t->exit_word, __ATOMIC_ACQUIRE) != 0) {
		return ESRCH;
	}
	if (n == 0) {
		return 0;
	}
	if (t == self()) {
		raise_here(n, SI_USER);
		return 0;
	}
	if ((__atomic_load_n(&t->signal_mask, __ATOMIC_ACQUIRE) & bit_of(n)) != 0) {
		__atomic_fetch_or(&t->own_pending, bit_of(n), __ATOMIC_ACQ_REL);
		event_raise();
		return 0;
	}
	return post(n);
}

int kill(pid_t pid, int n) noexcept
{
	if (n != 0 && !valid(n)) {
		return fail(EINVAL);
	}
	if (pid > 0 && pid != getpid()) {
		const int r = signal_child(pid, n);
		return r == 0 ? 0 : fail(r);
	}
	if (pid <= 0) { // the children first: this team may end by it
		const int64_t group = pid == 0 ? my_group() : -int64_t{pid};
		const int r = pid == -1 ? ESRCH : signal_group(group, n);
		if (group != my_group()) {
			return r == 0 ? 0 : fail(r);
		}
	}
	if (n == 0) {
		return 0;
	}
	// One that this thread takes has come before this returns, as POSIX has it.
	if ((self()->signal_mask & bit_of(n)) == 0) {
		raise_here(n, SI_USER);
		return 0;
	}
	const int r = post(n);
	return r == 0 ? 0 : fail(r);
}
int killpg(pid_t group, int n) noexcept
{
	return group < 0 ? fail(EINVAL) : kill(-group, n);
}

// ---- Waiting ------------------------------------------------------------------------------------

int sigsuspend(const sigset_t* mask) noexcept
{
	const uint64_t before = self()->signal_mask;
	const Seen first = event_now();
	set_mask(mask->__signals[0]);
	for (Seen seen = event_now(); !handler_ran(first); seen = event_now()) {
		event_wait(seen, UINT64_MAX);
	}
	set_mask(before);
	return fail(EINTR);
}
int pause(void) noexcept
{
	sigset_t mask{};
	mask.__signals[0] = self()->signal_mask;
	return sigsuspend(&mask);
}

int sigtimedwait(const sigset_t* __restrict set, siginfo_t* __restrict info,
                 const struct timespec* __restrict limit) noexcept
{
	uint64_t until = UINT64_MAX;
	if (limit != nullptr) {
		if (limit->tv_sec < 0 || limit->tv_nsec < 0 || limit->tv_nsec >= 1'000'000'000) {
			return fail(EINVAL);
		}
		uint64_t ns = 0;
		if (!__builtin_mul_overflow(static_cast<uint64_t>(limit->tv_sec), 1'000'000'000, &ns) &&
		    !__builtin_add_overflow(ns, static_cast<uint64_t>(limit->tv_nsec), &ns) &&
		    !__builtin_add_overflow(ns, monotonic_ns(), &ns)) {
			until = ns;
		}
	}
	const int n = wait_for_one(set->__signals[0], until, true);
	if (n < 0) {
		return fail(n);
	}
	if (info != nullptr) {
		*info = {};
		info->si_signo = n;
		info->si_code = SI_USER;
		info->si_uid = 1000;
		tell_child(*info);
	}
	return n;
}
int sigwaitinfo(const sigset_t* __restrict set, siginfo_t* __restrict info) noexcept
{
	return sigtimedwait(set, info, nullptr);
}
int sigwait(const sigset_t* __restrict set, int* __restrict signal) noexcept
{
	const int n = wait_for_one(set->__signals[0], UINT64_MAX, false);
	if (n < 0) {
		return n;
	}
	*signal = n;
	return 0;
}

// ---- Time ---------------------------------------------------------------------------------------

unsigned int alarm(unsigned int seconds) noexcept
{
	Alarm was{};
	(void)set_alarm(uint64_t{seconds} * 1'000'000'000, 0, was); // it has no way to fail
	return static_cast<unsigned int>((was.left + 999'999'999) / 1'000'000'000);
}

int setitimer(int which, const struct itimerval* __restrict value,
              struct itimerval* __restrict old) noexcept
{
	if (which != ITIMER_REAL) {
		return fail(which == ITIMER_VIRTUAL || which == ITIMER_PROF ? ENOSYS : EINVAL);
	}
	uint64_t in = 0, every = 0;
	if (value == nullptr) {
		return fail(EFAULT);
	}
	if (!to_ns(value->it_value, in) || !to_ns(value->it_interval, every)) {
		return fail(EINVAL);
	}
	Alarm was{};
	if (const int r = set_alarm(in, every, was); r != 0) {
		return fail(r);
	}
	if (old != nullptr) {
		*old = {.it_interval = to_timeval(was.every), .it_value = to_timeval(was.left)};
	}
	return 0;
}
int getitimer(int which, struct itimerval* out) noexcept
{
	if (which != ITIMER_REAL) {
		return fail(which == ITIMER_VIRTUAL || which == ITIMER_PROF ? ENOSYS : EINVAL);
	}
	const Hold l(g_alarm_lock);
	const uint64_t now = monotonic_ns();
	const uint64_t left = g_alarm_at == kNever ? 0 : g_alarm_at > now ? g_alarm_at - now : 1;
	*out = {.it_interval = to_timeval(g_alarm_every), .it_value = to_timeval(left)};
	return 0;
}

} // extern "C"
