/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * The host's version of the ABI's one header with machine code in it (LLD-12.2 §4.3, KD-16): a call
 * is a hand-over to the kernel's process. In a host program's include path it comes before
 * kernel/include.
 */
#ifndef KAOS_ABI_SYSCALL_H
#define KAOS_ABI_SYSCALL_H

#include <kaos/abi/types.h>

struct kaos_sysret {
	uint64_t status;
	uint64_t r1, r2, r3, r4;
};

#ifdef __cplusplus
extern "C" {
#endif
struct kaos_sysret kaos_host_call(uint64_t num, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
                                  uint64_t a4, uint64_t a5);
uint64_t kaos_host_ticks(void);
uint64_t kaos_host_thread_pointer(void);
#ifdef __cplusplus
}
#endif

static inline struct kaos_sysret kaos_syscall(uint64_t num, uint64_t a0, uint64_t a1, uint64_t a2,
                                              uint64_t a3, uint64_t a4, uint64_t a5)
{
	return kaos_host_call(num, a0, a1, a2, a3, a4, a5);
}

/* What RV64's short frame loses, a5 and up, is not visible here. */
static inline struct kaos_sysret kaos_syscall_short(uint64_t num, uint64_t a0, uint64_t a1,
                                                    uint64_t a2, uint64_t a3, uint64_t a4)
{
	return kaos_host_call(num, a0, a1, a2, a3, a4, 0x5EED5EED5EED5EEDull);
}

static inline uint64_t kaos_rdtime(void)
{
	return kaos_host_ticks();
}

static inline uint64_t kaos_thread_pointer(void)
{
	return kaos_host_thread_pointer();
}

#endif /* KAOS_ABI_SYSCALL_H */
