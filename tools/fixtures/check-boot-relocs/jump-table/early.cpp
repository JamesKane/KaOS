// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// check-boot-relocs' control (LLD-01.1 §8): an early_map with a switch, compiled with jump
// tables. The table in .rodata holds link-time addresses of .text.boot code, which would be
// wrong while the code runs at the load address.
using u64 = unsigned long;

extern "C" [[gnu::section(".text.boot")]] u64 early_map_fixture(u64 code, u64 v)
{
    switch (code) {
    case 0: return v + 3;
    case 1: return v * 7;
    case 2: return v ^ 9;
    case 3: return v - 11;
    case 4: return v << 2;
    case 5: return v >> 3;
    case 6: return v | 77;
    case 7: return v & 5;
    default: return 0;
    }
}
