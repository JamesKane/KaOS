/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* fts asks what kind of volume it is on, to trust a link count. Of ours it trusts none. */
#ifndef KAOS_FREEBSD_MOUNT_H
#define KAOS_FREEBSD_MOUNT_H

struct statfs {
	int f_flags;
	char f_fstypename[16];
};
#define fstatfs(fd, out) (-1)
#define _fstatfs(fd, out) (-1)
#define statfs(path, out) (-1)
#define MNT_AUTOMOUNTED 0

#endif
