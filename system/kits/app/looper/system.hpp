// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the messaging code asks of the kernel. libbe has it from the kernel's calls (system.cpp),
// the host's tests from the host.
#pragma once

#include <OS.h>
#include <kaos/abi/types.h>

namespace BPrivate {

// Deadlines are the kernel's: nanoseconds since the start of the machine.
using Deadline = uint64;
inline constexpr Deadline kForEver = 0, kNotAtAll = 1;
Deadline deadline_in(bigtime_t timeout); // B_INFINITE_TIMEOUT: for ever; 0 or less: not at all

// Sleeps while `word` is `expected`. False: the time is over.
bool word_wait(const uint32* word, uint32 expected, Deadline deadline);
void word_wake_all(const uint32* word);

team_id own_team();

kaos_handle_t signal_create(); // 0: no memory
void signal_raise(kaos_handle_t signal, uint64 bits);
uint64 signal_wait(kaos_handle_t signal, Deadline deadline); // takes every bit; 0: the time is over

// Prints it, and ends the team where the caller stands. BeOS's debugger().
extern void (*g_stop)(const char* text); // the tests' own
void stop(const char* text);
// One line for the log.
extern void (*g_report)(const char* text);
void report(const char* text);

} // namespace BPrivate
