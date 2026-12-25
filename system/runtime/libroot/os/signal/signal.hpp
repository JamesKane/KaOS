// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Signals (LLD-10.2 §5): what the parts of libroot ask of them.
#pragma once

#include "../thread/thread.hpp"
#include "pending.hpp"

#include <signal.h>
#include <ucontext.h>

namespace kaos::root {

// What a signal does. Never changed and never freed: whoever has read the pointer may use it, in a
// helper thread too, and a program has few different ones.
struct Disposition {
	union {
		void (*handler)(int);
		void (*action)(int, siginfo_t*, void*);
	};
	uint64_t mask;
	int flags;
	const Disposition* next; // of all that were made

	bool is_default() const { return handler == SIG_DFL; }
	bool is_ignored() const { return handler == SIG_IGN; }
	bool is_handler() const { return !is_default() && !is_ignored(); }
};

// The signals that a fault can be (§4.5).
inline constexpr uint64_t kFaultSignals =
    bit_of(SIGILL) | bit_of(SIGTRAP) | bit_of(SIGBUS) | bit_of(SIGSEGV);

const Disposition* action_of(int n);

// From the startup block: after threads_start().
void signals_start();
// The signal thread, made if there is none. False: it cannot be.
bool signal_thread_ensure();
// The team's control signal, and the Wait_Set of the signal thread, once there is one.
kaos_handle_t control_signal();
kaos_handle_t signal_set();
inline constexpr uint64_t kKeyboardCookie = UINT64_MAX; // there: a terminal's signals
// fd/terminal.cpp: what the keyboard said, for the group in the foreground.
void keyboard_signals();
// For its own work with the children (LLD-10.3 §4.4): a look now; SIGCHLD, and whoever waits.
void look_again();
void child_changed();
// Without a handler. Those that stop a team do not end it.
bool ends_a_team(int n);
// The fault thread serves the team's faults, or debug_server does.
bool faults_ensure();
void faults_leave();

// The mask of the running thread. What waited for the change is delivered before it returns.
void set_mask(uint64_t mask);
// A user thread comes and goes.
void count_mask(const Thread* t);
void uncount_mask(const Thread* t);

// On this thread: the action, now, or later if the thread blocks it (§4.7).
void raise_here(int n, int code);
// Calls the handler, on whatever thread, and tells those that wait for one.
void call_handler(const Disposition& d, int n, siginfo_t& info, ucontext_t& context);
// Before abort() does its worst: SIGABRT's handler.
void abort_handler();

// ---- Waiting for a signal (§4.6) ----

// Raised with `event` after each handler; `firm` counts those without SA_RESTART.
struct Seen {
	uint32_t event, handled, firm;
};
Seen event_now();
void event_raise();
bool handler_ran(const Seen& before);
bool firm_handler_ran(const Seen& before);
// Until something happens after `before`, or the time on the monotonic clock is there.
void event_wait(const Seen& before, uint64_t until_ns);

} // namespace kaos::root
