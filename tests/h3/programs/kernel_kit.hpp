// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#pragma once

#include <OS.h>
#include <kaos/abi/support.h>
#include <kaos/abi/types.h>

// With KAOS_KIT_IN_SERVICE, before anything else of the kit: the first thread's message page, the
// team's Domain and the support page.
void kernel_kit_begin(uint64 msg_page, kaos_handle_t domain, const kaos_support_page* support);

int team_main(
    const uint64* words); // the program's: what the test gave it. Its answer ends the team
[[noreturn]] void end_team(int code);
void write_log(const char* text); // a line
uint64 frames_charged();
kaos_handle_t thread_proof(thread_id thread); // a copy that can be sent, and only looked at
