/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * Types only, no functions (LLD-12.6 §4.3): libc++'s <atomic> reaches <__chrono/system_clock.h>
 * through atomic wait's backoff, and that names time_t. Declaring the type links nothing; a
 * header that calls time(), clock_gettime() or any other function still fails the probe.
 */
#ifndef KAOS_LIBC_MIN_TIME_H
#define KAOS_LIBC_MIN_TIME_H

typedef long time_t;

#endif
