// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// libsys-host in a program's process (LLD-12.2 §4.2-§4.6): the user side of the slots, the signal
// handlers and the agent. In the test's own process it serves the one thread of SysHost::enter.
//
// Everything here is outside "KaOS code": it is in a section of its own, no tick parks a thread in
// it, no sanitizer instruments it, and it makes the host's system calls itself.
#pragma once

#include <kaos/syshost/area.hpp>

namespace kaos::syshost::rt {

// Null, or what went wrong. Reserves the window, takes the signals and starts the agent.
const char* attach(Area* area, int ram_fd);
// The calling host thread takes `slot`; back when the kernel first runs it.
void take(Slot* slot);
// fn(a0, a1) as the KaOS thread of the slot taken: back when it has called thread_exit.
void run(void (*fn)(u64, u64), u64 a0, u64 a1);
u64 host_io(HostIo op, u64 file, u64 at, u64 memory, u64 bytes); // kCallHostIo
[[noreturn]] void park_forever();
[[noreturn]] void die(const char* what);

} // namespace kaos::syshost::rt
