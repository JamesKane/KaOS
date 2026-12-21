// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Where the portable core finds a Crucible's inline definitions (HLD-02 §4.5, K.46). The core
// names no architecture: each build defines KAOS_CRUCIBLE_DIR as the directory under kernel/
// that holds its Crucible (crucible/rv64 for the kernel, crucible/host for host tests), and a
// portable header includes its definitions with
//     #include KAOS_CRUCIBLE_INCLUDE(barrier.hpp)
#pragma once

#ifndef KAOS_CRUCIBLE_DIR
#error                                                                                             \
    "KAOS_CRUCIBLE_DIR is not defined: the build names the Crucible (crucible/rv64 or crucible/host)"
#endif

#define KAOS_CRUCIBLE_STR2(x) #x
#define KAOS_CRUCIBLE_STR(x) KAOS_CRUCIBLE_STR2(x)
// clang-format off: the path is pasted from tokens, so no spaces around the slash
#define KAOS_CRUCIBLE_INCLUDE(name) KAOS_CRUCIBLE_STR(KAOS_CRUCIBLE_DIR/name)
// clang-format on
