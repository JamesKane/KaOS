// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// This team's children, as libroot's other parts see them (LLD-10.3 §4.4, §4.5).
#pragma once

#include "../root.hpp"
#include "table.hpp"
#include "team_page.hpp"

namespace kaos::root {

// The page that the parent reads; one of nobody's, if there is no such parent.
TeamPage& team_page();
int64_t my_group();
int64_t my_session();

// A child that has started. Its handles, its mapped page and the record are the table's.
void child_add(Child* child, kaos_handle_t wait_set);

// ---- The signal thread's ----

// ENDED of the child with this pid.
void child_ended(int64_t pid, kaos_handle_t wait_set);
// Looks at those that the Wait_Set has no place for; when to look again, or UINT64_MAX.
uint64_t children_look(kaos_handle_t wait_set);
// What SIGCHLD's handler is told: of the last child that changed.
bool last_child(int64_t& pid, int& code, int& status);

// ---- Sending: an errno value ----

int signal_child(int64_t pid, int n);
// The group form, to those of my children that are in it. ESRCH: none is.
int signal_group(int64_t group, int n);
// Whether a child may join it.
bool group_exists(int64_t group);

} // namespace kaos::root
