/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * A thread's control block and dynamic thread vector (LLD-10.5 §3.2, §3.3). The block lies just
 * below `tp`: compiled code reads the stack guard at tp - 16. Append-only, like the kernel's ABI.
 */
#ifndef KAOS_TCB_H
#define KAOS_TCB_H

#include <kaos/abi/types.h>

enum {
	KAOS_TCB_SIZE = 128,
	KAOS_TCB_PRIVATE_SIZE = 1024, /* libroot's record, below the block (LLD-10.1 §3.3) */
	KAOS_TCB_ALIGN = 64,
	KAOS_TLS_DTV_OFFSET = 0x800, /* RISC-V's bias of dynamic offsets */
};

struct kaos_dtv {
	uint64_t generation; /* the loader's, this vector was built for */
	uint64_t count;      /* entries that follow */
	void* block[];       /* [m]: module m's block + KAOS_TLS_DTV_OFFSET, or null; [0] unused */
};

struct kaos_tcb {
	uint64_t reserved0[7];                   /* tp - 128 */
	const void* debug;                       /* tp - 72: struct r_debug, for the crash report */
	uint32_t flags;                          /* tp - 64 */
	uint32_t reserved1;                      /* tp - 60 */
	const struct kaos_support_page* support; /* tp - 56 */
	kaos_koid_t koid;                        /* tp - 48 */
	kaos_handle_t thread;                    /* tp - 40 */
	void* msg_page;                          /* tp - 32 */
	struct kaos_dtv* dtv;                    /* tp - 24 */
	uint64_t stack_guard;                    /* tp - 16 */
	void* self;                              /* tp - 8: tp itself */
};
#if UINTPTR_MAX == UINT64_MAX
KAOS_ABI_SIZE(struct kaos_tcb, 128);
KAOS_ABI_OFFSET(struct kaos_tcb, debug, 128 - 72);
KAOS_ABI_OFFSET(struct kaos_tcb, flags, 128 - 64);
KAOS_ABI_OFFSET(struct kaos_tcb, support, 128 - 56);
KAOS_ABI_OFFSET(struct kaos_tcb, koid, 128 - 48);
KAOS_ABI_OFFSET(struct kaos_tcb, thread, 128 - 40);
KAOS_ABI_OFFSET(struct kaos_tcb, msg_page, 128 - 32);
KAOS_ABI_OFFSET(struct kaos_tcb, dtv, 128 - 24);
KAOS_ABI_OFFSET(struct kaos_tcb, stack_guard, 128 - 16);
KAOS_ABI_OFFSET(struct kaos_tcb, self, 128 - 8);
#endif

/* The two words of the global offset table that __tls_get_addr takes. */
struct TlsIndex {
	uint64_t module;
	uint64_t offset;
};

#if defined(__riscv)
static inline struct kaos_tcb* kaos_this_tcb(void)
{
	char* tp = 0;
	__asm__("mv %0, tp" : "=r"(tp));
	return (struct kaos_tcb*)(tp - KAOS_TCB_SIZE);
}
#endif

#endif /* KAOS_TCB_H */
