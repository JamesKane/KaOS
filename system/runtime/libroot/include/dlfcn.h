/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* Shared objects at run time (LLD-10.5 §5.1). runtime_loader has these; the numbers are FreeBSD's.
 */
#ifndef _DLFCN_H
#define _DLFCN_H

#define RTLD_LAZY 0x1 /* the same as RTLD_NOW */
#define RTLD_NOW 0x2
#define RTLD_LOCAL 0
#define RTLD_GLOBAL 0x100 /* and never unloaded */
#define RTLD_NODELETE 0x1000
#define RTLD_NOLOAD 0x2000

#define RTLD_NEXT ((void*)-1)
#define RTLD_DEFAULT ((void*)-2)
#define RTLD_SELF ((void*)-3)

typedef struct {
	const char* dli_fname;
	void* dli_fbase;
	const char* dli_sname;
	void* dli_saddr;
} Dl_info;

#ifdef __cplusplus
extern "C" {
#endif

void* dlopen(const char* __path, int __mode);
void* dlsym(void* __handle, const char* __name);
int dlclose(void* __handle);
char* dlerror(void);
int dladdr(const void* __address, Dl_info* __info);

#ifdef __cplusplus
}
#endif

#endif /* _DLFCN_H */
