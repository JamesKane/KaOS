// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Error numbers (LLD-10.1 §2.2, §2.3): their texts, and what a kernel status is as one. An errno
// value is a native status_t, so it is negative and the values have wide gaps between them.
#ifndef KAOS_LIBROOT_ERRORS_H
#define KAOS_LIBROOT_ERRORS_H

#include <stdint.h>

extern "C" {

// Null for a number that is no error.
const char* kaos_root_error_text(int error);
const char* kaos_root_error_name(int error); // "EINVAL"
const char* kaos_root_signal_text(int signal);

// 0 for KAOS_OK, EIO for a status this version does not know.
int kaos_root_status_to_errno(uint64_t status);
}

#endif // KAOS_LIBROOT_ERRORS_H
