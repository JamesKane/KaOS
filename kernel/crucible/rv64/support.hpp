// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The user support page (LLD-02.1 §4.9): one frame, mapped read-only in every domain.
#pragma once

#include "layout.hpp"

#include <crucible/barrier.hpp>
#include <kaos/abi/support.h>
#include <sv/space.hpp>

namespace kaos::boot {
struct BootFacts;
}

namespace kaos::crucible {

// The page's frame, before any core schedules: their load words go there.
void support_alloc();
// The words written once, when every core that will run is up; the first memory counts.
void support_init(const boot::BootFacts& f, const CacheFacts& cache);
kaos_support_page& support();

// In a new domain's space; false if there is no frame for its tables.
bool support_map(sv::Space& s);
// A leaf's frame, when a space goes: the support page's is every domain's.
void user_leaf_free(u64 entry);

// Core 0, from a timer it has taken anyway: the memory counts, at most every 250 ms.
void support_tick(u64 now_ns);

} // namespace kaos::crucible
