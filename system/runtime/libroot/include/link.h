/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* The loaded images, as unwinders and debuggers want them (LLD-10.5 §3.4, §5.1). */
#ifndef _LINK_H
#define _LINK_H

#include <elf.h>
#include <stddef.h>
#include <stdint.h>

#define ElfW(type) Elf64_##type

struct dl_phdr_info {
	Elf64_Addr dlpi_addr;
	const char* dlpi_name;
	const Elf64_Phdr* dlpi_phdr;
	Elf64_Half dlpi_phnum;
	unsigned long long dlpi_adds;
	unsigned long long dlpi_subs;
	size_t dlpi_tls_modid;
	void* dlpi_tls_data;
};

struct link_map {
	Elf64_Addr l_addr; /* what is added to the image's own addresses */
	char* l_name;
	void* l_ld; /* its dynamic table */
	struct link_map *l_next, *l_prev;
};

struct r_debug {
	int r_version;
	struct link_map* r_map;
	Elf64_Addr r_brk; /* called before and after each change */
	enum { RT_CONSISTENT, RT_ADD, RT_DELETE } r_state;
	Elf64_Addr r_ldbase;
};

#ifdef __cplusplus
extern "C" {
#endif

int dl_iterate_phdr(int (*__callback)(struct dl_phdr_info*, size_t, void*), void* __argument);

#ifdef __cplusplus
}
#endif

#endif /* _LINK_H */
