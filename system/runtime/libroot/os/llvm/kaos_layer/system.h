// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What LLVM libc's portable code asks of KaOS's layer (LLD-10.1 §4.2), as plain functions: the
// files of os/llvm wrap them in LLVM's classes, and nothing below them knows LLVM. An `int` or
// `int64_t` answer below zero is an errno value, which on KaOS is negative (§2.2). None of them
// sets errno, and none is exported.
#ifndef KAOS_LAYER_SYSTEM_H
#define KAOS_LAYER_SYSTEM_H

#include <stddef.h>
#include <stdint.h>

struct timespec;

extern "C" {

int64_t kaos_root_read(int fd, void* data, size_t size);
int64_t kaos_root_write(int fd, const void* data, size_t size);
int64_t kaos_root_seek(int fd, int64_t offset, int whence);
int kaos_root_open(const char* path, int flags, unsigned mode);
int kaos_root_close(int fd);
// The file of `fd` at the number `at`, and `fd` is free: `at`, or an error.
int kaos_root_replace(int fd, int at);
int kaos_root_get_flags(int fd); // F_GETFL
int kaos_root_set_flags(int fd, int flags);

// `deadline` is absolute and may be null. 0: woken, or the word was not `expected`.
int kaos_root_futex_wait(const uint32_t* word, uint32_t expected, const struct timespec* deadline,
                         bool realtime);
int kaos_root_futex_wake(const uint32_t* word, uint32_t count);

int kaos_root_clock_gettime(int clock, struct timespec* out);
void kaos_root_random(void* out, size_t size);
void kaos_root_log(const char* text, size_t size);

[[noreturn]] void kaos_root_exit(int status);
[[noreturn]] void kaos_root_abort(void);

// file.cpp's, for exit(): writes out what every open FILE still holds.
void kaos_root_flush_files(void);
// freopen() on a FILE: 0, or an errno value. It is closed after an error.
int kaos_root_reopen(void* file, const char* path, const char* mode);
}

#endif // KAOS_LAYER_SYSTEM_H
