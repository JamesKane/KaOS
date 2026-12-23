// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#pragma once

inline constexpr int kAddonWords = 200;

// The add-on's: this thread's words, 1, 2, 3, 0, 0 … at first.
extern "C" int* addon_data();
// The program's: called with 1 by an add-on's constructor and with -1 by its destructor.
extern "C" void addon_event(int change);
