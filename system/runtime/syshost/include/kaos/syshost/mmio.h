/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * A register access in a host program (LLD-12.2 §4.9): the kernel's process looks up the page that
 * the KaOS kernel mapped and asks the test's board. Where none is mapped it is the fault that RV64
 * has.
 */
#ifndef KAOS_SYSHOST_MMIO_H
#define KAOS_SYSHOST_MMIO_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
uint64_t kaos_host_mmio_read(uint64_t at, uint32_t size);
void kaos_host_mmio_write(uint64_t at, uint32_t size, uint64_t value);
#ifdef __cplusplus
}
#endif

#endif /* KAOS_SYSHOST_MMIO_H */
