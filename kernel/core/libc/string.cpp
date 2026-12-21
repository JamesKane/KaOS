// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The five string functions the compiler and lib/ may call (libc-min/string.h; LLD-12.6 §4.3's
// allowed undefined symbols). Byte loops, word loops where both ends are 8-byte aligned.
// Compiled with -fno-builtin (kernel/CMakeLists.txt) so a loop is never turned back into a call
// to itself.
#include <libc-min/string.h>

#include <stdint.h>

extern "C" {

void* memcpy(void* dst, const void* src, size_t n)
{
    auto* d = static_cast<unsigned char*>(dst);
    const auto* s = static_cast<const unsigned char*>(src);
    if (((reinterpret_cast<uintptr_t>(d) | reinterpret_cast<uintptr_t>(s)) & 7) == 0) {
        for (; n >= 8; n -= 8, d += 8, s += 8) *reinterpret_cast<uint64_t*>(d) = *reinterpret_cast<const uint64_t*>(s);
    }
    while (n--) *d++ = *s++;
    return dst;
}

void* memmove(void* dst, const void* src, size_t n)
{
    auto* d = static_cast<unsigned char*>(dst);
    const auto* s = static_cast<const unsigned char*>(src);
    if (d == s || n == 0) return dst;
    if (d < s || d >= s + n) return memcpy(dst, src, n);
    while (n--) d[n] = s[n];
    return dst;
}

void* memset(void* dst, int c, size_t n)
{
    auto* d = static_cast<unsigned char*>(dst);
    const unsigned char b = static_cast<unsigned char>(c);
    if ((reinterpret_cast<uintptr_t>(d) & 7) == 0) {
        const uint64_t w = 0x0101010101010101ull * b;
        for (; n >= 8; n -= 8, d += 8) *reinterpret_cast<uint64_t*>(d) = w;
    }
    while (n--) *d++ = b;
    return dst;
}

int memcmp(const void* a, const void* b, size_t n)
{
    const auto* x = static_cast<const unsigned char*>(a);
    const auto* y = static_cast<const unsigned char*>(b);
    for (; n; n--, x++, y++)
        if (*x != *y) return *x < *y ? -1 : 1;
    return 0;
}

size_t strlen(const char* s)
{
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

}
