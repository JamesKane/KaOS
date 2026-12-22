// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The thread's saved state as the core sees it (LLD-01.2 §3, §5): `Frame` and its accessors,
// `Cause`, `ThreadContext`, `ExitKind`. The layout is the Crucible's; Crucible-Host compiles
// RV64's portable half unchanged (LLD-01.8 §5.1 "Context").
#pragma once

#include "arch.hpp"

#include KAOS_CRUCIBLE_INCLUDE(context.hpp)
