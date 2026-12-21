// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// check-kernel-symbols' control (LLD-12.6 §4.6): kernel code calling operator new.
#include <new>

extern "C" unsigned long fixture_alloc(unsigned long x)
{
    unsigned long* p = new unsigned long(x);
    return *p;
}
