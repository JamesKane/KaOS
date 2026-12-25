/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* FreeBSD's values (LLD-10.3 §2). */
#ifndef _KAOS_SPAWN_MACROS_H
#define _KAOS_SPAWN_MACROS_H

#define POSIX_SPAWN_RESETIDS 0x01
#define POSIX_SPAWN_SETPGROUP 0x02
#define POSIX_SPAWN_SETSCHEDPARAM 0x04
#define POSIX_SPAWN_SETSCHEDULER 0x08
#define POSIX_SPAWN_SETSIGDEF 0x10
#define POSIX_SPAWN_SETSIGMASK 0x20
#define POSIX_SPAWN_SETSID 0x100
/* KaOS: the program gets the keyboard's signals of its terminal, for the group that it says. */
#define POSIX_SPAWN_CONTROLLER_NP 0x1000

#endif /* _KAOS_SPAWN_MACROS_H */
