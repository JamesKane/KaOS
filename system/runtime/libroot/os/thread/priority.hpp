// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a thread runs on (LLD-10.1 §4.7, LLD-03.6 §4.1).
#pragma once

#include "thread.hpp"

#include <kaos/priority.hpp>

namespace kaos::root {

// The first thread's, by the context that the launcher made for it.
void priorities_start();
int32_t first_priority();

// A context for a thread of this priority, 0: the kernel has none left. `own`: it is that thread's
// alone and is closed with it; the others are the team's and stay.
kaos_handle_t context_for(int32_t priority, bool& own);
// A new one, that is nobody's yet.
kaos_handle_t make_context(int32_t priority);

// B_OK, or an error; then nothing has changed. The thread cannot end meanwhile.
int32_t set_priority(Thread* t, int32_t priority);

} // namespace kaos::root
