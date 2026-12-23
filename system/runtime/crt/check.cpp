// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Compiled with the crt objects and linked nowhere.
#include "abi_version.inc"

#include <kaos/abi/version.h>

static_assert(KAOS_NOTE_ABI_VERSION == KAOS_ABI_VERSION);
