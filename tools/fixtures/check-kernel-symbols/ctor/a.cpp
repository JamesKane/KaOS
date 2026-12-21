// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// check-kernel-symbols' control (LLD-12.6 §4.6): a global with a constructor.
extern "C" unsigned long fixture_value(unsigned long);

struct Dynamic {
    unsigned long v;
    Dynamic() : v(fixture_value(5)) {}
};

Dynamic g_fixture_dynamic;
