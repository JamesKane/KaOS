/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * What runtime_loader gives libroot beside <dlfcn.h> and <link.h> (LLD-10.5 §5.1): thread blocks,
 * the images' initialisers, and the list for get_next_image_info().
 */
#ifndef KAOS_RLD_H
#define KAOS_RLD_H

#include <kaos/tcb.h>

#ifdef __cplusplus
extern "C" {
#endif

struct KaosTlsArea {
	void* tp;     /* for kaos_thread_args.tp; the control block is filled but for the thread's own
	                 words: koid, thread, msg_page */
	void* memory; /* the loader's */
	uint64_t size;
};

struct KaosImageInfo {
	uint64_t id;   /* the loader service's */
	uint32_t type; /* 1 the program, 2 a library, 3 an add-on */
	uint32_t reserved;
	const char* name; /* the path, or the name in the boot image */
	void* text;
	uint64_t text_size;
	void* data;
	uint64_t data_size;
};

int __kaos_rld_tls_create(struct KaosTlsArea* out); /* 0, or a KAOS_* status */
void __kaos_rld_tls_destroy(struct KaosTlsArea* area);
void __kaos_rld_run_init(void);
void __kaos_rld_run_fini(void);
int __kaos_rld_image_info(int64_t cookie, struct KaosImageInfo* out); /* 0, or 1 after the last */
/* A thread_local destructor of the image at `address` waits (+1) or has run (-1): an image with one
 * outstanding stays loaded (§4.6). */
void __kaos_rld_hold(const void* address, int change);
void* __tls_get_addr(struct TlsIndex* index);

#ifdef __cplusplus
}
#endif

#endif /* KAOS_RLD_H */
