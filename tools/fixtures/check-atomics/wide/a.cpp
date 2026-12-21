// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// check-atomics' control for rule 4 (LLD-01.3 §4.4): a 128-bit atomic, which RV64 cannot do in
// one instruction, so it becomes a call to the __atomic library.
extern "C" unsigned __int128 fixture_wide(unsigned __int128* p, unsigned __int128 v)
{
    return __atomic_fetch_add(p, v, __ATOMIC_RELAXED);
}
