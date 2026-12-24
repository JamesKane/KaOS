/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * The door out of a SysHost (LLD-12.2 §4.9), for the programs of tests/fakes alone: the build links
 * kaos_host_io to no other. A file is one of the test's Options::files, by its place there. The
 * kernel's process does the work while the program is in the call: its core is not idle, so the
 * clock does not jump, and no KaOS thread is ever inside a function of the host.
 *
 * `to` and `from` are the program's own memory, outside the KaOS window. Each answers the bytes
 * that it moved, or -1.
 */
#ifndef KAOS_SYSHOST_HOST_IO_H
#define KAOS_SYSHOST_HOST_IO_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
int64_t kaos_host_file_size(uint32_t file);
int64_t kaos_host_file_read(uint32_t file, uint64_t offset, void* to, uint64_t bytes);
int64_t kaos_host_file_write(uint32_t file, uint64_t offset, const void* from, uint64_t bytes);
/* As a device, at the address that it has for a stream's memory. */
int64_t kaos_host_dma_read(uint64_t at, void* to, uint64_t bytes);
int64_t kaos_host_dma_write(uint64_t at, const void* from, uint64_t bytes);
#ifdef __cplusplus
}
#endif

#endif /* KAOS_SYSHOST_HOST_IO_H */
