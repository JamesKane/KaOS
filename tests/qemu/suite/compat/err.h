/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* <err.h> for FreeBSD's tests: libroot has none. */
#ifndef KAOS_SUITE_ERR_H
#define KAOS_SUITE_ERR_H
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define warnx(...) (fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))
#define warn(...) (fprintf(stderr, __VA_ARGS__), fprintf(stderr, ": %s\n", strerror(errno)))
#define errx(code, ...) (warnx(__VA_ARGS__), exit(code))
#define err(code, ...) (warn(__VA_ARGS__), exit(code))
#endif
