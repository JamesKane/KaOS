/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* Groups (LLD-10.1 §4.9): there is one, the user's. */
#ifndef _GRP_H
#define _GRP_H

#include <sys/types.h>

struct group {
	char* gr_name;
	char* gr_passwd;
	gid_t gr_gid;
	char** gr_mem;
};

#ifdef __cplusplus
extern "C" {
#endif

struct group* getgrnam(const char* __name);
struct group* getgrgid(gid_t __gid);
int getgrnam_r(const char* __name, struct group* __group, char* __buffer, size_t __size,
               struct group** __result);
int getgrgid_r(gid_t __gid, struct group* __group, char* __buffer, size_t __size,
               struct group** __result);

#ifdef __cplusplus
}
#endif

#endif /* _GRP_H */
