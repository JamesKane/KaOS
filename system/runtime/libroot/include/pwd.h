/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* Users (LLD-10.1 §4.9): there is one, and no file that lists them. */
#ifndef _PWD_H
#define _PWD_H

#include <sys/types.h>

struct passwd {
	char* pw_name;
	char* pw_passwd;
	uid_t pw_uid;
	gid_t pw_gid;
	char* pw_gecos;
	char* pw_dir;
	char* pw_shell;
};

#ifdef __cplusplus
extern "C" {
#endif

struct passwd* getpwnam(const char* __name);
struct passwd* getpwuid(uid_t __uid);
int getpwnam_r(const char* __name, struct passwd* __user, char* __buffer, size_t __size,
               struct passwd** __result);
int getpwuid_r(uid_t __uid, struct passwd* __user, char* __buffer, size_t __size,
               struct passwd** __result);

#ifdef __cplusplus
}
#endif

#endif /* _PWD_H */
