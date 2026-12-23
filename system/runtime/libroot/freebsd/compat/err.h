/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* FreeBSD's warnx, for getopt_long. */
#ifndef KAOS_FREEBSD_ERR_H
#define KAOS_FREEBSD_ERR_H

#include <stdio.h>

#define warnx(...)                                                                                 \
	do {                                                                                           \
		fprintf(stderr, __VA_ARGS__);                                                              \
		fputc('\n', stderr);                                                                       \
	} while (0)

#endif
