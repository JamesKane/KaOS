// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The page-table code a Crucible gives the core (LLD-01.5 §4.1, §5.2): `sv::Space`, `sv::Gather`,
// `sv::translate` and the PTE bits, portable and free of assembly. The core names no
// architecture; this header takes the build's Crucible's. Crucible-Host compiles RV64's table
// code unchanged over its fake physical memory (LLD-01.8 §4.4), so both resolve to the same code.
#pragma once

#include "arch.hpp"

#include KAOS_CRUCIBLE_INCLUDE(space.hpp)
