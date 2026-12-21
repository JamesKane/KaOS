// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// check-no-dynrel's control (LLD-01.1 §8): a global with a constructor, which puts an
// .init_array entry in the object.
extern "C" unsigned long fixture_value(unsigned long);

struct Dynamic {
    unsigned long v;
    Dynamic() : v(fixture_value(3)) {}
};

Dynamic g_fixture_dynamic;
