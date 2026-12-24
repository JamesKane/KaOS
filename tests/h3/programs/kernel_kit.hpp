// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#pragma once

#include <OS.h>

int team_main(
    const uint64* words); // the program's: what the test gave it. Its answer ends the team
[[noreturn]] void end_team(int code);
void write_log(const char* text); // a line
uint64 frames_charged();
