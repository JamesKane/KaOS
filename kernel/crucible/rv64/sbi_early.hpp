// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The legacy SBI console (EID 1, one ecall per character), the only output before the early
// console exists (LLD-01.1 §6). M1.console builds the early console (DBCN when probed) on top.
#pragma once

#include "layout.hpp"

namespace kaos::crucible::sbi_early {

inline void putc(char c)
{
    register long a0 asm("a0") = static_cast<unsigned char>(c);
    register long a7 asm("a7") = 1;
    asm volatile("ecall" : "+r"(a0) : "r"(a7) : "a1", "memory");
}

inline void puts(const char* s)
{
    while (*s != '\0')
        putc(*s++);
}

inline void puthex(u64 v)
{
    puts("0x");
    for (int shift = 60; shift >= 0; shift -= 4) {
        const unsigned d = unsigned(v >> shift) & 15;
        putc(static_cast<char>(d < 10 ? '0' + d : 'a' + d - 10));
    }
}

}  // namespace kaos::crucible::sbi_early
