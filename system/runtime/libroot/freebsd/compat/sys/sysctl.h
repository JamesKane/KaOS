/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* setmode() asks here for the umask. It cannot be had without changing it, but in umask() itself.
 */
#ifndef KAOS_FREEBSD_SYSCTL_H
#define KAOS_FREEBSD_SYSCTL_H

#define CTL_KERN 0
#define KERN_PROC 0
#define KERN_PROC_UMASK 0
#define sysctl(...) (-1)

#endif
